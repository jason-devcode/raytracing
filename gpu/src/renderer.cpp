#include "renderer.h"
#include "textures.h"

#include <chrono>

#include <cmath>
#include <cstring>
#include <fstream>

#ifndef RT_SHADER_PATH
#define RT_SHADER_PATH "raytrace.spv"
#endif

static constexpr uint32_t kMaxObjects = 1u << 18;

// Mismo formato que "struct Obj" del shader (std430).
struct ObjGPU {
    float albedoRefl[4];
    uint32_t info[4];  // x = tipo (0 esfera, 1 malla), y = semilla de textura
    float prev[3][4];  // transformación objeto->mundo del fotograma anterior
    float extra[4];    // x = radio envolvente (ray cone y filtrado de texturas)
};
static_assert(sizeof(ObjGPU) == 96, "ObjGPU debe coincidir con el shader");

// Mismo formato que el uniform "Frame" del shader (std140: todo vec4).
static constexpr int kMaxLights = 16;
struct FrameUBO {
    float camPos[4], camFwd[4], camRight[4], camUp[4];
    float prevPos[4], prevFwd[4], prevRight[4], prevUp[4];
    float sunTime[4];
    float p0[4];
    float p1[4];
    int32_t size[4];
    float sunColor[4];            // rgb = luz del sol o de la luna, w = noche
    int32_t lightInfo[4];         // x = número de luces
    float lightPos[kMaxLights][4];   // xyz, w = radio de la bombilla
    float lightColor[kMaxLights][4]; // rgb = color x intensidad, w = alcance
};

// ---------------------------------------------------------------- la plataforma y sus luces
//
// Una losa de 10x10 de mosaico en el centro del mar, con una farola en cada esquina y tres
// farolillos de colores flotando alrededor. Todo son instancias del mismo BLAS de caja que
// las esferas: el shader decide si es una caja o una esfera según el tipo del objeto.
static constexpr float kPlatformHalf = 5.0f;
static constexpr float kPlatformTop = 0.8f;    // por encima de las olas más altas
static constexpr float kPlatformBottom = -0.6f; // hundida en el agua

// Las luces en el instante t: las 4 farolas son fijas; los farolillos giran despacio
// alrededor de la plataforma y suben y bajan con las olas.
static std::vector<PointLight> platformLights(float t, const Ocean& oc) {
    std::vector<PointLight> L;
    const float post = kPlatformHalf - 0.8f, lampY = kPlatformTop + 2.2f + 0.12f;
    for (int i = 0; i < 4; ++i) {
        float sx = (i & 1) ? 1.0f : -1.0f, sz = (i & 2) ? 1.0f : -1.0f;
        L.push_back({Vec3(sx * post, lampY, sz * post), 0.14f, Vec3(1.0f, 0.72f, 0.42f) * 9.0f, 18.0f});
    }
    const Vec3 colors[3] = {Vec3(0.3f, 0.8f, 1.0f), Vec3(1.0f, 0.3f, 0.75f), Vec3(0.5f, 1.0f, 0.4f)};
    for (int i = 0; i < 3; ++i) {
        float a = float(i) * 2.0944f + 0.15f * t;
        float x = std::cos(a) * 6.6f, z = std::sin(a) * 6.6f;
        float y = ocean::height(x, z, oc) + 0.9f + 0.15f * std::sin(1.7f * t + float(i));
        L.push_back({Vec3(x, y, z), 0.22f, colors[i] * 3.5f, 14.0f});
    }
    return L;
}

static void boxTransform(const Vec3& c, const Vec3& half, float m[3][4]) {
    std::memset(m, 0, sizeof(float) * 12);
    m[0][0] = half.x;
    m[1][1] = half.y;
    m[2][2] = half.z;
    m[0][3] = c.x;
    m[1][3] = c.y;
    m[2][3] = c.z;
}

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

// Matriz 3x4 de una malla instanciada: mundo = pos + rotY((p - pivot) * escala).
static void meshTransform(const MeshInstance& mi, float m[3][4]) {
    const float c = std::cos(mi.yaw), s = std::sin(mi.yaw), k = mi.scale;
    const float r[3][3] = {{c * k, 0, s * k}, {0, k, 0}, {-s * k, 0, c * k}};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) m[i][j] = r[i][j];
        m[i][3] = (&mi.pos.x)[i] - (r[i][0] * mi.pivot.x + r[i][1] * mi.pivot.y + r[i][2] * mi.pivot.z);
    }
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

    // Descriptores: TLAS, 3 imágenes de salida, objetos, parámetros del fotograma, y las
    // normales e índices de la malla.
    VkDescriptorSetLayoutBinding b[8]{};
    const VkDescriptorType types[8] = {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                       VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                       VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                       VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    for (uint32_t i = 0; i < 8; ++i) {
        b[i].binding = i;
        b[i].descriptorType = types[i];
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 8;
    lci.pBindings = b;
    VK_CHECK(vkCreateDescriptorSetLayout(vk->device, &lci, nullptr, &setLayout));

    VkDescriptorPoolSize sizes[4] = {{VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 4},
                                     {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 12},
                                     {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 12},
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
    // Cronómetros de la GPU: 4 marcas por fotograma en vuelo.
    VkQueryPoolCreateInfo qci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qci.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qci.queryCount = 4 * VkContext::kFramesInFlight;
    VK_CHECK(vkCreateQueryPool(vk->device, &qci, nullptr, &queries));
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(vk->physical, &props);
    timestampPeriodNs = props.limits.timestampPeriod;
    // Hasta que haya malla, unos buffers mínimos para que los descriptores sean válidos.
    meshNormals = vk->createBuffer(16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
    meshIndices = vk->createBuffer(16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
    writeMeshDescriptors();
    return true;
}

void GpuRenderer::writeMeshDescriptors() {
    for (Slot& s : slots) {
        VkDescriptorBufferInfo ni{meshNormals.buffer, 0, VK_WHOLE_SIZE}, ii{meshIndices.buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet wr[2]{};
        for (int i = 0; i < 2; ++i) {
            wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[i].dstSet = s.set;
            wr[i].dstBinding = uint32_t(6 + i);
            wr[i].descriptorCount = 1;
            wr[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        }
        wr[0].pBufferInfo = &ni;
        wr[1].pBufferInfo = &ii;
        vkUpdateDescriptorSets(vk->device, 2, wr, 0, nullptr);
    }
}

void GpuRenderer::setMesh(const Mesh& mesh) {
    vkDeviceWaitIdle(vk->device);
    destroyAccel(*vk, meshBlas);
    for (Buffer* b : {&meshVertices, &meshNormals, &meshIndices}) vk->destroyBuffer(*b);
    // Posiciones (para el BLAS), normales (vec4, para el shader) e índices (para ambos).
    const auto& P = mesh.positions();
    const auto& N = mesh.normals();
    const auto& I = mesh.indices();
    std::vector<float> pos(P.size() * 3), nrm(N.size() * 4);
    for (size_t i = 0; i < P.size(); ++i) {
        pos[3 * i] = P[i].x; pos[3 * i + 1] = P[i].y; pos[3 * i + 2] = P[i].z;
        nrm[4 * i] = N[i].x; nrm[4 * i + 1] = N[i].y; nrm[4 * i + 2] = N[i].z; nrm[4 * i + 3] = 0;
    }
    const VkBufferUsageFlags asInput =
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    meshVertices = vk->createBuffer(pos.size() * 4, asInput, false);
    meshIndices = vk->createBuffer(I.size() * 4, asInput | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
    meshNormals = vk->createBuffer(nrm.size() * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                   false);
    vk->upload(meshVertices, pos.data(), pos.size() * 4);
    vk->upload(meshNormals, nrm.data(), nrm.size() * 4);
    vk->upload(meshIndices, I.data(), I.size() * 4);
    meshBlas = buildBlasTriangles(*vk, meshVertices, uint32_t(P.size()), meshIndices, uint32_t(I.size() / 3));
    meshMin = mesh.boundsMin();
    meshMax = mesh.boundsMax();
    writeMeshDescriptors();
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
    currentSlot = slotIndex;
    // Tiempos de GPU del último fotograma que usó este hueco (su fence ya se esperó).
    uint64_t ts[4];
    if (s.timed && vkGetQueryPoolResults(vk->device, queries, uint32_t(slotIndex * 4), 4, sizeof ts, ts,
                                         sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        const double toMs = double(timestampPeriodNs) * 1e-6;
        gpuMs[0] = float(double(ts[1] - ts[0]) * toMs);
        gpuMs[1] = float(double(ts[2] - ts[1]) * toMs);
        gpuMs[2] = float(double(ts[3] - ts[2]) * toMs);
    }
    vkCmdResetQueryPool(cmd, queries, uint32_t(slotIndex * 4), 4);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, queries, uint32_t(slotIndex * 4));
    s.timed = true;

    // 1) Instancias y datos de los objetos. Cada objeto: una instancia en el TLAS (qué BLAS
    //    y con qué transformación) y una entrada en objs[] (material y posición anterior).
    instances.clear();
    auto* objs = static_cast<ObjGPU*>(s.objs.mapped);
    // kind: 0 esfera, 1 malla, 2 caja, 3 bombilla. material: 1 textura, 2 mosaico.
    auto add = [&](const float m[3][4], const float prev[3][4], uint32_t kind, const Vec3& albedo, float refl,
                   uint32_t seed, float boundRadius, uint32_t material, const Vec3& meshCenter) {
        const bool isMesh = kind == 1;
        if (instances.size() >= kMaxObjects) return;
        uint32_t i = uint32_t(instances.size());
        VkAccelerationStructureInstanceKHR inst{};
        std::memcpy(&inst.transform, m, sizeof(float) * 12);
        inst.instanceCustomIndex = i;
        inst.mask = kind == 3 ? 0x02 : 0x01; // las bombillas no hacen sombra (ver el shader)
        inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        inst.accelerationStructureReference = isMesh ? meshBlas.address : sphereBlas.address;
        instances.push_back(inst);
        ObjGPU& o = objs[i];
        put(o.albedoRefl, albedo, refl);
        o.info[0] = kind;
        o.info[1] = seed;
        o.info[2] = material;
        o.info[3] = 0;
        std::memcpy(o.prev, prev, sizeof(float) * 12);
        o.extra[0] = boundRadius;
        o.extra[1] = meshCenter.x;
        o.extra[2] = meshCenter.y;
        o.extra[3] = meshCenter.z;
    };
    float m[3][4], pm[3][4];
    Vec3 meshCenter(0, 0, 0);
    if (meshBlas.handle) meshCenter = (meshMin + meshMax) * 0.5f;
    lights.clear();
    if (in.platform) {
        // Plataforma de mosaico (estática).
        const Vec3 half(kPlatformHalf, 0.5f * (kPlatformTop - kPlatformBottom), kPlatformHalf);
        const Vec3 center(0, 0.5f * (kPlatformTop + kPlatformBottom), 0);
        boxTransform(center, half, m);
        add(m, m, 2, Vec3(0.5f, 0.5f, 0.5f), 0.2f, 0, 1e6f, 2, Vec3(0, 0, 0));
        // Farolas (poste metálico + bombilla) y farolillos (sólo bombilla).
        lights = platformLights(in.scene.ocean.time, in.scene.ocean);
        std::vector<PointLight> prevLights = platformLights(in.prevScene.ocean.time, in.prevScene.ocean);
        for (size_t i = 0; i < lights.size(); ++i) {
            const PointLight &L = lights[i], &P = prevLights[i];
            if (i < 4) {
                float h = 0.5f * (L.pos.y - L.bulbRadius - kPlatformTop);
                boxTransform(Vec3(L.pos.x, kPlatformTop + h, L.pos.z), Vec3(0.05f, h, 0.05f), m);
                add(m, m, 2, Vec3(0.06f, 0.06f, 0.07f), 0.45f, 0, 1e6f, 0, Vec3(0, 0, 0));
            }
            Sphere b{L.pos, L.bulbRadius, Vec3(0, 0, 0), 0}, pb{P.pos, P.bulbRadius, Vec3(0, 0, 0), 0};
            sphereTransform(b, m);
            sphereTransform(pb, pm);
            // La bombilla se ve con el color de su luz. Si su brillo fuera el de lo que emite, el
            // tonemap la dejaría blanca; con un pico de ~2.2 conserva el color.
            float peak = std::max(L.color.x, std::max(L.color.y, L.color.z));
            add(m, pm, 3, L.color * (2.2f / peak), 0, 0, L.bulbRadius, 0, Vec3(0, 0, 0));
        }
        // La tetera, quieta sobre la plataforma (sólo gira).
        if (in.scene.meshInst.mesh && meshBlas.handle) {
            MeshInstance mi = in.scene.meshInst, pmi = in.prevScene.meshInst.mesh ? in.prevScene.meshInst : mi;
            mi.pos = Vec3(0, kPlatformTop, 0);
            pmi.pos = mi.pos;
            meshTransform(mi, m);
            meshTransform(pmi, pm);
            add(m, pm, 1, mi.albedo, mi.reflectivity, 0, mi.boundRadius, 0, meshCenter); // porcelana lisa
        }
    } else {
        // Plaza: esferas animadas...
        const auto& sph = in.scene.spheres;
        for (size_t i = 0; i < sph.size(); ++i) {
            sphereTransform(sph[i], m);
            sphereTransform(i < in.prevScene.spheres.size() ? in.prevScene.spheres[i] : sph[i], pm);
            // Misma semilla de textura que plazaTexSeed() en la CPU.
            add(m, pm, 0, sph[i].albedo, sph[i].reflectivity, tex::mix(uint32_t(i) * 0x9e3779b9u + 0x1234567u),
                sph[i].radius, 1, Vec3(0, 0, 0));
        }
        // ... y la tetera del centro.
        if (in.scene.meshInst.mesh && meshBlas.handle) {
            const MeshInstance& mi = in.scene.meshInst;
            meshTransform(mi, m);
            meshTransform(in.prevScene.meshInst.mesh ? in.prevScene.meshInst : mi, pm);
            add(m, pm, 1, mi.albedo, mi.reflectivity, 0, mi.boundRadius, 0, meshCenter); // porcelana lisa
        }
    }
    // Mundo infinito: todos los objetos a menos de la distancia de visión.
    auto c0 = std::chrono::steady_clock::now();
    collectGridObjects(in.camera.pos, in.viewDist, in.scene.ocean, gridNow);
    for (const GridObject& g : gridNow) {
        GridObject prev;
        if (!gridObjectAt(g.ix, g.iz, in.prevScene.ocean, prev) || prev.teapot != g.teapot) prev = g;
        if (g.teapot) {
            if (!meshBlas.handle) continue;
            meshTransform(g.inst, m);
            meshTransform(prev.inst, pm);
        } else {
            Sphere a{g.center, g.radius, g.albedo, g.reflectivity}, b{prev.center, prev.radius, g.albedo, 0};
            sphereTransform(a, m);
            sphereTransform(b, pm);
        }
        add(m, pm, g.teapot ? 1 : 0, g.albedo, g.reflectivity, g.texSeed, g.radius, 1, meshCenter);
    }
    lastInstances = instances.size();
    cpuInstancesMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - c0).count();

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
    // De noche la luz direccional es la luna: más débil, azulada y desde otro sitio.
    const Vec3 moonDir = normalize(Vec3(-0.8f, 0.35f, 0.3f));
    put(u.sunTime, in.night ? moonDir : in.scene.sunDir, in.scene.ocean.time);
    put(u.sunColor, in.night ? Vec3(0.10f, 0.12f, 0.20f) : Vec3(1.6f, 1.6f, 1.6f), in.night ? 1.0f : 0.0f);
    u.lightInfo[0] = int32_t(std::min<size_t>(lights.size(), kMaxLights));
    for (int i = 0; i < u.lightInfo[0]; ++i) {
        put(u.lightPos[i], lights[i].pos, lights[i].bulbRadius);
        put(u.lightColor[i], lights[i].color, lights[i].range);
    }
    u.p0[0] = in.jitterX;
    u.p0[1] = in.jitterY;
    u.p0[2] = 2.0f * c.tanHalfFovY / float(renderH) * in.footprint; // ángulo del ray cone por píxel
    u.p0[3] = in.viewDist;
    u.p1[0] = in.scene.ocean.amp;
    u.p1[1] = c.nearZ;
    u.p1[2] = c.farZ;
    u.size[0] = int32_t(renderW);
    u.size[1] = int32_t(renderH);
    u.size[2] = in.samplesPerPixel;
    u.size[3] = in.frameIndex;
    u.p1[3] = in.ambientOcclusion ? 1.0f : 0.0f;
    std::memcpy(s.ubo.mapped, &u, sizeof u);

    // 3) Construir el TLAS y esperar a que termine antes de trazar.
    s.tlas.build(*vk, cmd, instances);
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, queries,
                        uint32_t(slotIndex * 4 + 1));

    // 4) Imágenes de salida en layout GENERAL (escritura desde el shader).
    for (const Image* img : {&colorImg, &depthImg, &motionImg})
        VkContext::imageBarrier(cmd, img->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_ACCESS_SHADER_WRITE_BIT);

    // 5) Un hilo por píxel, en grupos de 8x8.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeLayout, 0, 1, &s.set, 0, nullptr);
    vkCmdDispatch(cmd, (renderW + 7) / 8, (renderH + 7) / 8, 1);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queries, uint32_t(slotIndex * 4 + 2));
}

void GpuRenderer::markPostProcessDone(VkCommandBuffer cmd) {
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, queries, uint32_t(currentSlot * 4 + 3));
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
    destroyAccel(*vk, meshBlas);
    for (Buffer* b : {&meshVertices, &meshNormals, &meshIndices}) vk->destroyBuffer(*b);
    vkDestroyQueryPool(vk->device, queries, nullptr);
    vkDestroyPipeline(vk->device, pipeline, nullptr);
    vkDestroyPipelineLayout(vk->device, pipeLayout, nullptr);
    vkDestroyDescriptorPool(vk->device, pool, nullptr);
    vkDestroyDescriptorSetLayout(vk->device, setLayout, nullptr);
    vk = nullptr;
}
