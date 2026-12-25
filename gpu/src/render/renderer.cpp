#include "renderer.h"
#include "city_lights.h"
#include "descriptors.h"
#include "light_grid.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

bool GpuRenderer::init(VkContext& ctx, uint32_t w, uint32_t h, std::string& error) {
    vk = &ctx;
    renderW = w;
    renderH = h;

    store.init(*vk);
    meshLib.init(*vk);
    // Descriptores: TLAS, 3 imágenes de salida, objetos, parámetros del fotograma, y los datos
    // de las mallas: normales y UVs por esquina, info por triángulo, materiales y texturas.
    constexpr VkDescriptorType A = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, I = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, B = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                               U = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, T = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    // Los números de rt/bindings.glsl. (El 8 y el 11 están libres: ahí se quedan, sin nada.)
    constexpr VkDescriptorType types[] = {A, I, I, I, B, U, B, B, B, B, T, B, B, B, B, B, B, T, T, T, T, T, T, T, T};
    constexpr uint32_t kBindings = uint32_t(std::size(types));
    VkDescriptorSetLayoutBinding b[kBindings]{};
    for (uint32_t i = 0; i < kBindings; ++i) {
        b[i].binding = i;
        b[i].descriptorType = types[i];
        b[i].descriptorCount = i == 10 ? kMaxTextures : i == 8 || i == 11 ? 0 : 1; // 10: todas las texturas de las mallas
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = kBindings;
    lci.pBindings = b;
    VK_CHECK(vkCreateDescriptorSetLayout(vk->device, &lci, nullptr, &setLayout));

    VkDescriptorPoolSize sizes[5] = {{VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 4},
                                     {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 12},
                                     {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 32},
                                     {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4},
                                     {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, (kMaxTextures + 8) * VkContext::kFramesInFlight}};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = VkContext::kFramesInFlight;
    pci.poolSizeCount = 5;
    pci.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(vk->device, &pci, nullptr, &pool));


    if (!pickPipe.create(vk->device, "pick", setLayout, 8, error)) return false;

    // Recursos por fotograma en vuelo: el TLAS y los buffers del fotograma N no se pueden
    // tocar mientras la GPU aún está trazando el N-1.
    constexpr VkBufferUsageFlags kStorage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    constexpr auto kShared = VkContext::Memory::Shared;
    for (Slot& s : slots) {
        s.tlas.init(*vk, kMaxObjects);
        s.ubo = vk->createBuffer(sizeof(FrameUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, kShared);
        s.lights = vk->createBuffer(sizeof(LightGPU) * kMaxLights, kStorage, kShared);
        s.lamps = vk->createBuffer(sizeof(EmitterGPU) * std::max(CityLights::kMaxLamps, kMaxEmitters), kStorage, kShared);
        s.lightGrid = vk->createBuffer(std::max(lightgrid::kBufferWords, CityLights::kBufferWords) * 4, kStorage, kShared);
        s.pick = vk->createBuffer(32, kStorage, VkContext::Memory::Host);
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &setLayout;
        VK_CHECK(vkAllocateDescriptorSets(vk->device, &ai, &s.set));
        DescriptorWriter(vk->device, s.set).accel(0, s.tlas.handle()).storage(4, store.objects()).uniform(5, s.ubo).storage(7, s.pick).storage(12, s.lamps).storage(15, s.lights).storage(16, s.lightGrid);
        meshLib.writeDescriptors(s.set);
        s.meshes = meshLib.version();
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

    if (!sky.init(*vk, error)) return false;
    if (!ocean.init(*vk, error)) return false;
    for (Slot& s : slots) {
        DescriptorWriter(vk->device, s.set).texture(22, ocean.sampler(), ocean.slopes()).texture(23, ocean.sampler(), ocean.heights());
    }
    atmosphere.init();
    for (Slot& s : slots) {
        s.air = vk->createImage(Atmosphere::kWidth, Atmosphere::kHeight, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        s.airData = vk->createBuffer(size_t(Atmosphere::kWidth) * Atmosphere::kHeight * 16, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
        VkCommandBuffer c = vk->beginOneShot();
        VkContext::imageBarrier(c, s.air.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        vk->endOneShot(c);
        DescriptorWriter(vk->device, s.set).texture(24, sky.sampler(), s.air.view);
    }
    return true;
}

bool GpuRenderer::prepare(RayProgram program, std::string& error) {
    static constexpr const char* kNames[] = {"raytrace", "raytrace_interior", "raytrace_city", "material"};
    ComputePipeline& p = programs[size_t(program)];
    if (p.pipeline) return true;
    if (program == RayProgram::Material && !ground.init(*vk, setLayout, error)) return false;
    return p.create(vk->device, kNames[size_t(program)], setLayout, 0, error, program == RayProgram::Material ? ground.layout() : VK_NULL_HANDLE);
}

void GpuRenderer::createImages() {
    const VkImageUsageFlags u = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    colorImg = vk->createImage(renderW, renderH, VK_FORMAT_R16G16B16A16_SFLOAT, u);
    depthImg = vk->createImage(renderW, renderH, VK_FORMAT_R32_SFLOAT, u);
    motionImg = vk->createImage(renderW, renderH, VK_FORMAT_R16G16_SFLOAT, u);
    for (Buffer& r : reservoirs)
        r = vk->createBuffer(size_t(renderW) * renderH * 48, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
    historyFrames = 0;
    writeImageDescriptors();
}

void GpuRenderer::destroyImages() {
    vk->destroyImage(colorImg);
    vk->destroyImage(depthImg);
    vk->destroyImage(motionImg);
    for (Buffer& r : reservoirs) vk->destroyBuffer(r);
}

void GpuRenderer::writeImageDescriptors() {
    // Reservorios: el hueco i escribe en reservoirs[i] y lee los del otro hueco, que es el
    // fotograma anterior (los huecos se alternan).
    for (int i = 0; i < VkContext::kFramesInFlight; ++i)
        DescriptorWriter(vk->device, slots[i].set).target(1, colorImg.view).target(2, depthImg.view).target(3, motionImg.view).storage(13, reservoirs[1 - i]).storage(14, reservoirs[i]);
}

void GpuRenderer::resize(uint32_t w, uint32_t h) {
    vkDeviceWaitIdle(vk->device);
    destroyImages();
    renderW = w;
    renderH = h;
    createImages();
}

void GpuRenderer::readTimestamps(Slot& s, int slotIndex) {
    // Tiempos de GPU del último fotograma que usó este hueco (su fence ya se esperó).
    uint64_t ts[4];
    if (s.timed && vkGetQueryPoolResults(vk->device, queries, uint32_t(slotIndex * 4), 4, sizeof ts, ts,
                                         sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        const double toMs = double(timestampPeriodNs) * 1e-6;
        gpuMs[0] = float(double(ts[1] - ts[0]) * toMs);
        gpuMs[1] = float(double(ts[2] - ts[1]) * toMs);
        gpuMs[2] = float(double(ts[3] - ts[2]) * toMs);
    }
}

void GpuRenderer::record(VkCommandBuffer cmd, int slotIndex, const FrameInput& in) {
    Slot& s = slots[slotIndex];
    currentSlot = slotIndex;
    readTimestamps(s, slotIndex);
    vkCmdResetQueryPool(cmd, queries, uint32_t(slotIndex * 4), 4);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, queries, uint32_t(slotIndex * 4));
    s.timed = true;

    // 1) Los objetos y las luces: los del escenario y, encima, los de la escena editable.
    const auto c0 = std::chrono::steady_clock::now();
    if (s.meshes != meshLib.version()) { // ha entrado o salido alguna malla (la GPU ya no usa este hueco)
        meshLib.writeDescriptors(s.set);
        s.meshes = meshLib.version();
    }
    readPick(s);
    store.beginFrame();
    lights.clear();
    static const std::vector<ObjectId> kNothing;
    InstanceBuilder builder(store, slotIndex, s.tlas.instances(), s.tlas.capacity(), s.owners);
    BuildContext ctx{in, meshLib, store, builder, lights, in.hidden ? *in.hidden : kNothing, in.hiddenVersion};
    Scenario& scenario = *in.scenario;
    const ScenarioInfo& info = scenario.info();
    scenario.build(ctx);
    if (in.layer) in.layer->build(ctx);
    lastInstances = builder.size();

    // 2) Las luces y su rejilla.
    writeLights(in, s);
    cpuInstancesMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - c0).count();

    // 3) El cielo y los parámetros del fotograma.
    fillFrameUniform(cmd, in, s);

    if (info.program == RayProgram::Material) {
        const PlaneLook& l = in.look.plane;
        uint64_t key = 14695981039346656037ull;
        const float all[] = {float(l.mode), float(l.seed), l.wear, l.cracks, l.relief};
        for (size_t i = 0; i < sizeof all; ++i) key = (key ^ reinterpret_cast<const uint8_t*>(all)[i]) * 1099511628211ull;
        ground.update(cmd, slotIndex, s.set, in.camera, 2.0f * in.camera.tanHalfFovY / float(renderH) * in.footprint, key);
    }

    // 4) Construir el TLAS y esperar a que termine antes de trazar.
    s.tlas.build(*vk, cmd, uint32_t(lastInstances));
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    // Los reservorios que escribió el fotograma anterior (otro comando, misma cola) tienen que
    // estar escritos antes de leerlos; y los que vamos a sobrescribir, ya leídos.
    VkMemoryBarrier rb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    rb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
    rb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &rb, 0,
                         nullptr, 0, nullptr);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, queries,
                        uint32_t(slotIndex * 4 + 1));

    // 5) Imágenes de salida en layout GENERAL (escritura desde el shader).
    for (const Image* img : {&colorImg, &depthImg, &motionImg})
        VkContext::imageBarrier(cmd, img->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_ACCESS_SHADER_WRITE_BIT);

    // Mientras se traza, unas filas más del cielo siguiente (la barrera de arriba, en el próximo
    // fotograma, las deja listas para leer).
    if (info.sky) sky.bakeRows(cmd);

    // 6) Un hilo por píxel, en grupos de 8x8.
    const ComputePipeline& rays = programs[size_t(info.program)];
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, rays.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, rays.layout, 0, 1, &s.set, 0, nullptr);
    if (info.program == RayProgram::Material) {
        const VkDescriptorSet more = ground.set(slotIndex);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, rays.layout, 1, 1, &more, 0, nullptr);
    }
    vkCmdDispatch(cmd, (renderW + 7) / 8, (renderH + 7) / 8, 1);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queries, uint32_t(slotIndex * 4 + 2));

    // 7) Si se ha preguntado qué hay en un punto, un rayo más.
    if (in.pickX >= 0) {
        const float at[2] = {in.pickX, in.pickY};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pickPipe.pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pickPipe.layout, 0, 1, &s.set, 0, nullptr);
        vkCmdPushConstants(cmd, pickPipe.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof at, at);
        vkCmdDispatch(cmd, 1, 1, 1);
        VkMemoryBarrier hb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        hb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        hb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0, nullptr, 0, nullptr);
        s.picking = true;
    }
}

// La respuesta del último fotograma que usó este hueco (ya ha terminado), antes de que se borre qué era cada cosa.
void GpuRenderer::readPick(Slot& s) {
    if (!s.picking) return;
    s.picking = false;
    float point[4];
    uint32_t object;
    std::memcpy(point, s.pick.mapped, sizeof point);
    std::memcpy(&object, static_cast<const char*>(s.pick.mapped) + sizeof point, sizeof object);
    Picked p;
    p.point = Vec3(point[0], point[1], point[2]);
    p.distance = point[3];
    if (p.distance >= 0) {
        const uint32_t base = store.dynamicBase(int(&s - slots));
        p.object = object < InstanceStore::kStatic ? store.staticOwner(object) : object - base < s.owners.size() ? s.owners[object - base] : 0;
    }
    picked = p;
}

// Las luces del fotograma, en el formato del programa que las va a usar.
void GpuRenderer::writeLights(const FrameInput& in, Slot& s) {
    const ScenarioInfo& info = in.scenario->info();
    const float power = in.look.lamps;
    auto* emitters = static_cast<EmitterGPU*>(s.lamps.mapped);
    s.emitters = 0;
    if (info.cityLights) {
        s.lampCorner = cityLights.write(lights, in.camera.pos, power, emitters, static_cast<uint32_t*>(s.lightGrid.mapped));
        return;
    }
    if (const SceneLights* room = in.scenario->room()) { // luces de área: las de la habitación y, como bombillas, las puntuales
        const auto put1 = [&](EmitterGPU e, float k) {
            if (s.emitters >= kMaxEmitters) return;
            for (float& c : e.color) c *= k;
            emitters[s.emitters++] = e;
        };
        const bool night = in.look.clock && in.night;
        for (size_t i = 0; i < room->emitters.size(); ++i) put1(room->emitters[i], i < room->nightFrom || night ? power : 0.0f);
        for (const PointLight& l : lights) put1(bulbEmitter(l.pos, l.bulbRadius, l.color * (1.0f / (l.bulbRadius * l.bulbRadius))), power);
        return;
    }
    const int count = int(std::min<size_t>(lights.size(), kMaxLights));
    auto* lg = static_cast<LightGPU*>(s.lights.mapped);
    for (int i = 0; i < count; ++i) {
        LightGPU l;
        put(l.pos, lights[size_t(i)].pos, lights[size_t(i)].bulbRadius);
        put(l.color, lights[size_t(i)].color * power, lights[size_t(i)].range);
        lg[i] = l;
    }
    lightgrid::write(lights, count, static_cast<uint32_t*>(s.lightGrid.mapped));
}


void GpuRenderer::markPostProcessDone(VkCommandBuffer cmd) {
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, queries, uint32_t(currentSlot * 4 + 3));
}

void GpuRenderer::destroy() {
    if (!vk) return;
    vkDeviceWaitIdle(vk->device);
    for (Slot& s : slots) {
        s.tlas.destroy(*vk);
        vk->destroyImage(s.air);
        vk->destroyBuffer(s.airData);
        vk->destroyBuffer(s.ubo);
        vk->destroyBuffer(s.lights);
        vk->destroyBuffer(s.lightGrid);
        vk->destroyBuffer(s.lamps);
        vk->destroyBuffer(s.pick);
    }
    destroyImages();
    store.destroy();
    ground.destroy();
    meshLib.destroy();
    sky.destroy();
    ocean.destroy();
    vkDestroyQueryPool(vk->device, queries, nullptr);
    for (ComputePipeline& p : programs) p.destroy(vk->device);
    pickPipe.destroy(vk->device);
    vkDestroyDescriptorPool(vk->device, pool, nullptr);
    vkDestroyDescriptorSetLayout(vk->device, setLayout, nullptr);
    vk = nullptr;
}
