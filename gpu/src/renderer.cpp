#include "renderer.h"

#include <cstring>
#include <fstream>

#ifndef RT_SHADER_PATH
#define RT_SHADER_PATH "raytrace.spv"
#endif

static constexpr uint32_t kMaxObjects = 1u << 18;

// Mismo formato que "struct Obj" del shader (std430).
struct ObjGPU {
    float albedoRefl[4];
    uint32_t info[4];
    float prev[3][4]; // transformación objeto->mundo del fotograma anterior
};
static_assert(sizeof(ObjGPU) == 80, "ObjGPU debe coincidir con el shader");

// Mismo formato que el uniform "Frame" del shader (std140: todo vec4).
struct FrameUBO {
    float camPos[4], camFwd[4], camRight[4], camUp[4];
    float prevPos[4], prevFwd[4], prevRight[4], prevUp[4];
    float sunTime[4];
    float p0[4];
    float p1[4];
    int32_t size[4];
};

static void put(float* dst, const Vec3& v, float w) {
    dst[0] = v.x; dst[1] = v.y; dst[2] = v.z; dst[3] = w;
}

// Matriz 3x4 de una esfera: la esfera unidad escalada por r y trasladada a c.
static void sphereTransform(const Sphere& s, float m[3][4]) {
    std::memset(m, 0, sizeof(float) * 12);
    m[0][0] = m[1][1] = m[2][2] = s.radius;
    m[0][3] = s.center.x;
    m[1][3] = s.center.y;
    m[2][3] = s.center.z;
}

static std::vector<uint32_t> readSpirv(const char* path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return {};
    size_t n = size_t(f.tellg());
    std::vector<uint32_t> code(n / 4);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(code.data()), std::streamsize(n));
    return code;
}

bool GpuRenderer::init(VkContext& ctx, uint32_t w, uint32_t h, std::string& error) {
    vk = &ctx;
    renderW = w;
    renderH = h;

    // BLAS compartido por todas las esferas: una caja que envuelve a la esfera unidad.
    const float mn[3] = {-1, -1, -1}, mx[3] = {1, 1, 1};
    sphereBlas = buildBlasAabb(*vk, mn, mx);

    // Descriptores: TLAS, 3 imágenes de salida, objetos y parámetros del fotograma.
    VkDescriptorSetLayoutBinding b[6]{};
    const VkDescriptorType types[6] = {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                       VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                       VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER};
    for (uint32_t i = 0; i < 6; ++i) {
        b[i].binding = i;
        b[i].descriptorType = types[i];
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 6;
    lci.pBindings = b;
    VK_CHECK(vkCreateDescriptorSetLayout(vk->device, &lci, nullptr, &setLayout));

    VkDescriptorPoolSize sizes[4] = {{VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 4},
                                     {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 12},
                                     {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4},
                                     {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4}};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = VkContext::kFramesInFlight;
    pci.poolSizeCount = 4;
    pci.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(vk->device, &pci, nullptr, &pool));

    // Pipeline de cómputo con el shader compilado a SPIR-V.
    std::vector<uint32_t> code = readSpirv(RT_SHADER_PATH);
    if (code.empty()) {
        error = std::string("No se encontró el shader ") + RT_SHADER_PATH;
        return false;
    }
    VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smci.codeSize = code.size() * 4;
    smci.pCode = code.data();
    VkShaderModule module;
    VK_CHECK(vkCreateShaderModule(vk->device, &smci, nullptr, &module));
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &setLayout;
    VK_CHECK(vkCreatePipelineLayout(vk->device, &plci, nullptr, &pipeLayout));
    VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpci.stage.module = module;
    cpci.stage.pName = "main";
    cpci.layout = pipeLayout;
    VK_CHECK(vkCreateComputePipelines(vk->device, VK_NULL_HANDLE, 1, &cpci, nullptr, &pipeline));
    vkDestroyShaderModule(vk->device, module, nullptr);

    // Recursos por fotograma en vuelo: el TLAS y los buffers del fotograma N no se pueden
    // tocar mientras la GPU aún está trazando el N-1.
    for (Slot& s : slots) {
        s.tlas.init(*vk, kMaxObjects);
        s.objs = vk->createBuffer(sizeof(ObjGPU) * kMaxObjects, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
        s.ubo = vk->createBuffer(sizeof(FrameUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true);
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &setLayout;
        VK_CHECK(vkAllocateDescriptorSets(vk->device, &ai, &s.set));

        VkAccelerationStructureKHR tl = s.tlas.handle();
        VkWriteDescriptorSetAccelerationStructureKHR asw{
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
        asw.accelerationStructureCount = 1;
        asw.pAccelerationStructures = &tl;
        VkDescriptorBufferInfo objInfo{s.objs.buffer, 0, VK_WHOLE_SIZE}, uboInfo{s.ubo.buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet wr[3]{};
        for (auto& x : wr) {
            x.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            x.dstSet = s.set;
            x.descriptorCount = 1;
        }
        wr[0].pNext = &asw;
        wr[0].dstBinding = 0;
        wr[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        wr[1].dstBinding = 4;
        wr[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        wr[1].pBufferInfo = &objInfo;
        wr[2].dstBinding = 5;
        wr[2].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        wr[2].pBufferInfo = &uboInfo;
        vkUpdateDescriptorSets(vk->device, 3, wr, 0, nullptr);
    }
    createImages();
    return true;
}

void GpuRenderer::createImages() {
    const VkImageUsageFlags u = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    colorImg = vk->createImage(renderW, renderH, VK_FORMAT_R16G16B16A16_SFLOAT, u);
    depthImg = vk->createImage(renderW, renderH, VK_FORMAT_R32_SFLOAT, u);
    motionImg = vk->createImage(renderW, renderH, VK_FORMAT_R16G16_SFLOAT, u);
    imagesFresh = true;
    writeImageDescriptors();
}

void GpuRenderer::destroyImages() {
    vk->destroyImage(colorImg);
    vk->destroyImage(depthImg);
    vk->destroyImage(motionImg);
}

void GpuRenderer::writeImageDescriptors() {
    for (Slot& s : slots) {
        VkDescriptorImageInfo ii[3] = {{VK_NULL_HANDLE, colorImg.view, VK_IMAGE_LAYOUT_GENERAL},
                                       {VK_NULL_HANDLE, depthImg.view, VK_IMAGE_LAYOUT_GENERAL},
                                       {VK_NULL_HANDLE, motionImg.view, VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet wr[3]{};
        for (int i = 0; i < 3; ++i) {
            wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[i].dstSet = s.set;
            wr[i].dstBinding = uint32_t(1 + i);
            wr[i].descriptorCount = 1;
            wr[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            wr[i].pImageInfo = &ii[i];
        }
        vkUpdateDescriptorSets(vk->device, 3, wr, 0, nullptr);
    }
}

void GpuRenderer::resize(uint32_t w, uint32_t h) {
    vkDeviceWaitIdle(vk->device);
    destroyImages();
    renderW = w;
    renderH = h;
    createImages();
}

void GpuRenderer::record(VkCommandBuffer cmd, int slotIndex, const FrameInput& in) {
    Slot& s = slots[slotIndex];

    // 1) Instancias y datos de los objetos: de momento, las esferas de la plaza.
    instances.clear();
    auto* objs = static_cast<ObjGPU*>(s.objs.mapped);
    const auto& sph = in.scene.spheres;
    for (size_t i = 0; i < sph.size() && i < kMaxObjects; ++i) {
        VkAccelerationStructureInstanceKHR inst{};
        float m[3][4];
        sphereTransform(sph[i], m);
        std::memcpy(&inst.transform, m, sizeof m);
        inst.instanceCustomIndex = uint32_t(i);
        inst.mask = 0xFF;
        inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        inst.accelerationStructureReference = sphereBlas.address;
        instances.push_back(inst);

        ObjGPU& o = objs[i];
        put(o.albedoRefl, sph[i].albedo, sph[i].reflectivity);
        o.info[0] = 0; // esfera
        o.info[1] = uint32_t(i);
        o.info[2] = o.info[3] = 0;
        const Sphere& prev = i < in.prevScene.spheres.size() ? in.prevScene.spheres[i] : sph[i];
        sphereTransform(prev, o.prev);
    }
    lastInstances = instances.size();

    // 2) Parámetros del fotograma.
    FrameUBO u{};
    const Camera &c = in.camera, &p = in.prevCamera;
    put(u.camPos, c.pos, c.tanHalfFovY);
    put(u.camFwd, c.forward, c.aspect);
    put(u.camRight, c.right, 0);
    put(u.camUp, c.up, 0);
    put(u.prevPos, p.pos, p.tanHalfFovY);
    put(u.prevFwd, p.forward, p.aspect);
    put(u.prevRight, p.right, 0);
    put(u.prevUp, p.up, 0);
    put(u.sunTime, in.scene.sunDir, in.scene.ocean.time);
    u.p0[0] = in.jitterX;
    u.p0[1] = in.jitterY;
    u.p0[2] = 2.0f * c.tanHalfFovY / float(renderH) * in.footprint; // ángulo del ray cone por píxel
    u.p0[3] = in.viewDist;
    u.p1[0] = in.scene.ocean.amp;
    u.p1[1] = c.nearZ;
    u.p1[2] = c.farZ;
    u.size[0] = int32_t(renderW);
    u.size[1] = int32_t(renderH);
    std::memcpy(s.ubo.mapped, &u, sizeof u);

    // 3) Construir el TLAS y esperar a que termine antes de trazar.
    s.tlas.build(*vk, cmd, instances);
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);

    // 4) Imágenes de salida en layout GENERAL (escritura desde el shader).
    for (const Image* img : {&colorImg, &depthImg, &motionImg})
        VkContext::imageBarrier(cmd, img->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_ACCESS_SHADER_WRITE_BIT);

    // 5) Un hilo por píxel, en grupos de 8x8.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeLayout, 0, 1, &s.set, 0, nullptr);
    vkCmdDispatch(cmd, (renderW + 7) / 8, (renderH + 7) / 8, 1);
}

void GpuRenderer::blitToSwapchain(VkCommandBuffer cmd, VkImage swapImage, VkExtent2D extent, const Image& src) {
    VkContext::imageBarrier(cmd, src.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    VkContext::imageBarrier(cmd, swapImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[1] = {int32_t(src.width), int32_t(src.height), 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstOffsets[1] = {int32_t(extent.width), int32_t(extent.height), 1};
    vkCmdBlitImage(cmd, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, swapImage,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    VkContext::imageBarrier(cmd, swapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                            VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
    VkContext::imageBarrier(cmd, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0);
}

void GpuRenderer::destroy() {
    if (!vk) return;
    vkDeviceWaitIdle(vk->device);
    for (Slot& s : slots) {
        s.tlas.destroy(*vk);
        vk->destroyBuffer(s.objs);
        vk->destroyBuffer(s.ubo);
    }
    destroyImages();
    destroyAccel(*vk, sphereBlas);
    vkDestroyPipeline(vk->device, pipeline, nullptr);
    vkDestroyPipelineLayout(vk->device, pipeLayout, nullptr);
    vkDestroyDescriptorPool(vk->device, pool, nullptr);
    vkDestroyDescriptorSetLayout(vk->device, setLayout, nullptr);
    vk = nullptr;
}
