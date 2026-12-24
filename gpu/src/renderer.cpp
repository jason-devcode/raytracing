#include "renderer.h"
#include "city_lights.h"
#include "foliage.h"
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

    // BLAS compartido por todas las esferas: una caja que envuelve a la esfera unidad.
    const float mn[3] = {-1, -1, -1}, mx[3] = {1, 1, 1};
    sphereBlas = buildBlasAabb(*vk, mn, mx);
    {
        const float v[24] = {-1, -1, -1, 1, -1, -1, -1, 1, -1, 1, 1, -1, -1, -1, 1, 1, -1, 1, -1, 1, 1, 1, 1, 1};
        const uint32_t idx[36] = {0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4,
                                  2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5};
        const VkBufferUsageFlags asInput =
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        boxVertices = vk->createBuffer(sizeof v, asInput, false);
        boxIndices = vk->createBuffer(sizeof idx, asInput, false);
        vk->upload(boxVertices, v, sizeof v);
        vk->upload(boxIndices, idx, sizeof idx);
        boxBlas = buildBlasTriangles(*vk, boxVertices, 8, boxIndices, 12);
    }

    // Descriptores: TLAS, 3 imágenes de salida, objetos, parámetros del fotograma, y los datos
    // de las mallas: normales y UVs por esquina, info por triángulo, materiales y texturas.
    constexpr uint32_t kBindings = 25;
    VkDescriptorSetLayoutBinding b[kBindings]{};
    const VkDescriptorType types[kBindings] = {
        VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
    for (uint32_t i = 0; i < kBindings; ++i) {
        b[i].binding = i;
        b[i].descriptorType = types[i];
        b[i].descriptorCount = i == 10 ? kMaxTextures : i == 7 || i == 8 || i == 11 ? 0 : 1; // 10: todas las texturas de las mallas; 7, 8 y 11, libres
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


    // Pipeline de cómputo con el shader compilado a SPIR-V.
    if (!pipe.create(vk->device, "raytrace", setLayout, 0, error)) return false;

    if (!interiorPipe.create(vk->device, "raytrace_interior", setLayout, 0, error)) return false;
    emitterBuf = vk->createBuffer(sizeof(EmitterGPU) * kMaxEmitters, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VkContext::Memory::Shared);

    // Recursos por fotograma en vuelo: el TLAS y los buffers del fotograma N no se pueden
    // tocar mientras la GPU aún está trazando el N-1.
    for (Slot& s : slots) {
        s.tlas.init(*vk, kMaxObjects);
        s.objs = vk->createBuffer(sizeof(ObjGPU) * kMaxObjects, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VkContext::Memory::Shared);
        s.ubo = vk->createBuffer(sizeof(FrameUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VkContext::Memory::Shared);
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
        s.lights = vk->createBuffer(sizeof(LightGPU) * kMaxLights, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VkContext::Memory::Shared);
        VkDescriptorBufferInfo li{s.lights.buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet lw{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        lw.dstSet = s.set;
        lw.dstBinding = 15;
        lw.descriptorCount = 1;
        lw.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        lw.pBufferInfo = &li;
        vkUpdateDescriptorSets(vk->device, 1, &lw, 0, nullptr);
        s.lamps = vk->createBuffer(sizeof(EmitterGPU) * citylights::kMaxLamps, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VkContext::Memory::Shared);
        s.lightGrid = vk->createBuffer(std::max(lightgrid::kBufferWords, citylights::kBufferWords) * 4,
                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VkContext::Memory::Shared);
        VkDescriptorBufferInfo gi{s.lightGrid.buffer, 0, VK_WHOLE_SIZE};
        lw.dstBinding = 16;
        lw.pBufferInfo = &gi;
        vkUpdateDescriptorSets(vk->device, 1, &lw, 0, nullptr);
        VkDescriptorBufferInfo ei{emitterBuf.buffer, 0, VK_WHOLE_SIZE};
        lw.dstBinding = 12;
        lw.pBufferInfo = &ei;
        vkUpdateDescriptorSets(vk->device, 1, &lw, 0, nullptr);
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

    meshLib.init(*vk);
    for (Slot& s : slots) meshLib.writeDescriptors(s.set);
    if (!sky.init(*vk, error)) return false;
    if (!ocean.init(*vk, error)) return false;
    for (Slot& s : slots) {
        const VkDescriptorImageInfo ii[2] = {{ocean.sampler(), ocean.slopes(), VK_IMAGE_LAYOUT_GENERAL},
                                             {ocean.sampler(), ocean.heights(), VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = s.set;
        w.dstBinding = 22; // y 23
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &ii[0];
        vkUpdateDescriptorSets(vk->device, 1, &w, 0, nullptr);
        w.dstBinding = 23;
        w.pImageInfo = &ii[1];
        vkUpdateDescriptorSets(vk->device, 1, &w, 0, nullptr);
    }
    atmosphere.init();
    for (Slot& s : slots) {
        s.air = vk->createImage(Atmosphere::kWidth, Atmosphere::kHeight, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        s.airData = vk->createBuffer(size_t(Atmosphere::kWidth) * Atmosphere::kHeight * 16, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
        VkCommandBuffer c = vk->beginOneShot();
        VkContext::imageBarrier(c, s.air.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        vk->endOneShot(c);
        const VkDescriptorImageInfo ii{sky.sampler(), s.air.view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = s.set;
        w.dstBinding = 24;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &ii;
        vkUpdateDescriptorSets(vk->device, 1, &w, 0, nullptr);
    }
    createProceduralMeshes();
    scenarios[0] = makeSeaScenario();
    scenarios[1] = makeValleyScenario();
    scenarios[2] = makeInteriorScenario(false);
    scenarios[3] = makePavilionScenario();
    scenarios[4] = makeInteriorScenario(true);
    scenarios[5] = makeCityScenario();
    return true;
}

int GpuRenderer::addMesh(const Mesh& mesh, std::string& error) {
    const int i = meshLib.add(mesh, error);
    for (Slot& s : slots) meshLib.writeDescriptors(s.set);
    return i;
}

void GpuRenderer::setMesh(const Mesh& mesh) {
    std::string err;
    teapotMesh = addMesh(mesh, err);
}

bool GpuRenderer::setCenterModel(const Mesh& mesh, std::string& error) {
    centerMesh = addMesh(mesh, error);
    return centerMesh >= 0;
}

void GpuRenderer::releaseScenes() {
    if (!baseMeshes) baseMeshes = meshLib.count(); // la primera vez: todavía sólo están las de siempre
    meshLib.keepFirst(baseMeshes);
    mouldMesh.clear();
    city = {};
    interiorMesh[0] = interiorMesh[1] = pavilionMesh = windowsMesh = tuftMesh = rockMesh = -1;
    for (int i = 0; i < 3; ++i) treeMesh[i] = bushMesh[i] = -1;
    for (Slot& s : slots) meshLib.writeDescriptors(s.set);
}

void GpuRenderer::finishBatch() {
    meshLib.endBatch();
    for (Slot& s : slots) meshLib.writeDescriptors(s.set);
}

bool GpuRenderer::fits(size_t triangles, std::string& error) const {
    // Por triángulo: normales, tangentes, UV, vértices y su BLAS (con la copia para subirlos). Más lo que
    // ocupan sus texturas, ya preparadas, y un margen.
    const double need = double(triangles) * 190.0 + double(meshLib.preparedBytes()) + 150e6;
    const double have = double(vk->freeVideoMemory());
    if (need < have) return true;
    char text[160];
    std::snprintf(text, sizeof text, "no cabe en la tarjeta: necesita unos %.1f GB y quedan %.1f GB libres", need / 1e9, have / 1e9);
    error = text;
    return false;
}

bool GpuRenderer::setInterior(int which, const Mesh& mesh, const std::vector<Mesh>& moulds, std::string& error) {
    meshLib.beginBatch();
    mouldMesh.clear();
    for (const Mesh& m : moulds) mouldMesh.push_back(meshLib.add(m, error));
    interiorMesh[which] = meshLib.add(mesh, error); // espera a que la GPU esté libre
    finishBatch();
    return interiorMesh[which] >= 0;
}

bool GpuRenderer::prepareCity(std::string& error) {
    return cityPipe.pipeline || cityPipe.create(vk->device, "raytrace_city", setLayout, 0, error);
}

bool GpuRenderer::setCity(CityCatalog catalog, CityMeshes& m, std::string& error) {
    meshLib.beginBatch();
    const int common = meshLib.add(m.materials, error);
    bool ok = common >= 0;
    for (size_t i = 0; i < catalog.moulds.size() && ok; ++i) {
        catalog.moulds[i].mesh = m.own[i] ? meshLib.add(m.meshes[i], error) : meshLib.add(m.meshes[i], error, &m.materials, common);
        ok = catalog.moulds[i].mesh >= 0;
        m.meshes[i] = Mesh();
    }
    finishBatch();
    if (ok) {
        city = std::move(catalog);
        cityRelief = meshLib.firstMaterial(common) + int(m.materials.materials().size()) - kCityReliefs;
    }
    return ok;
}

void GpuRenderer::writeEmitters(float k) {
    roomLamps = k;
    auto* out = static_cast<EmitterGPU*>(emitterBuf.mapped);
    for (int i = 0; i < emitterCount; ++i) {
        out[i] = roomEmitters[size_t(i)];
        const float on = i < dayEmitters || lampsOn ? k : 0.0f;
        for (float& c : out[i].color) c *= on;
    }
}

void GpuRenderer::useInteriorLights(const SceneLights& l) {
    vkDeviceWaitIdle(vk->device); // el buffer lo puede estar leyendo el fotograma anterior
    emitterCount = int(std::min<size_t>(l.emitters.size(), size_t(kMaxEmitters)));
    roomEmitters = l.emitters;
    dayEmitters = int(l.emitters.size());
    if (l.hasRoom) addStudyLamps(roomEmitters);
    emitterCount = int(std::min<size_t>(roomEmitters.size(), size_t(kMaxEmitters)));
    glassLamp = -1;
    for (int i = 0; i < meshLib.materialCount(); ++i)
        if (l.hasRoom && meshLib.materialName(i) == "modern_ceiling_lamp_01_glass") glassLamp = i;
    writeEmitters(1.0f);
    roomSunDir = l.sunDir;
    roomSun = l.sun;
    roomSunRadius = l.sunRadius;
    roomAmbient = l.ambient;
    room = &l;
}

bool GpuRenderer::setPavilion(const Mesh& mesh, std::string& error) {
    meshLib.beginBatch();
    pavilionMesh = meshLib.add(mesh, error);
    std::string err;
    windowsMesh = meshLib.add(makePavilionWindows(), err);
    for (uint32_t i = 0; i < 3; ++i) {
        treeMesh[i] = meshLib.add(makeTree(i + 1), err);
        bushMesh[i] = meshLib.add(makeBush(i + 1, i > 0), err);
    }
    tuftMesh = meshLib.add(makeTuft(1), err);
    rockMesh = meshLib.add(makeRock(1), err);
    finishBatch();
    return pavilionMesh >= 0;
}

void GpuRenderer::createProceduralMeshes() {
    // El parche de pasto del valle: un césped de 1500 briznas cortas en 1x1 m, cada una un
    // triángulo afilado (dos esquinas en la base y la punta) con altura, grosor, giro e
    // inclinación al azar. UV: v = 0 en la base y 1 en la punta (el shader la aclara arriba).
    // Tres parches distintos (otras briznas al azar), para que no se repita el mismo patrón.
    for (uint32_t variant = 0; variant < 3; ++variant) {
        std::vector<Vec3> P;
        std::vector<uint32_t> I;
        std::vector<float> UV;
        // Repartidas en una rejilla de 39x39 con un desplazamiento al azar dentro de cada celda
        // (no del todo al azar: eso deja grumos y calvas).
        constexpr uint32_t kGrid = 39;
        for (uint32_t b = 0; b < kGrid * kGrid; ++b) {
            const uint32_t k = 0x6000u + variant * 0x100000u + b * 8u;
            const float gx = (float(b % kGrid) + hash01(k)) / float(kGrid), gz = (float(b / kGrid) + hash01(k + 1)) / float(kGrid);
            const Vec3 base(gx - 0.5f, 0.0f, gz - 0.5f);
            const float yaw = hash01(k + 2) * 6.2831853f, w = 0.008f + 0.008f * hash01(k + 3);
            const float hgt = 0.06f + 0.06f * hash01(k + 4) + 0.02f * hash01(k + 5);  // césped: 6-14 cm
            const float leanA = hash01(k + 6) * 6.2831853f, lean = (0.10f + 0.25f * hash01(k + 7)) * hgt;
            const Vec3 side(std::cos(yaw) * w, 0.0f, std::sin(yaw) * w);
            const Vec3 tip = base + Vec3(std::cos(leanA) * lean, hgt, std::sin(leanA) * lean);
            const uint32_t i0 = uint32_t(P.size());
            P.push_back(base - side);
            P.push_back(base + side);
            P.push_back(tip);
            I.insert(I.end(), {i0, i0 + 1, i0 + 2});
            UV.insert(UV.end(), {0.0f, 0.0f, 1.0f, 0.0f, 0.5f, 1.0f});
        }
        Mesh patch;
        patch.setTriangles(std::move(P), std::move(I), std::move(UV));
        std::string err;
        grassMesh[variant] = addMesh(patch, err);
    }
    // Un cristal de cuarzo: prisma hexagonal de radio 1 (de y = -1 a 0.55) con punta piramidal
    // hasta y = 1, en el espacio [-1, 1] como la caja (se coloca con la misma transformación).
    // Caras planas: cada triángulo con su normal de cara, hacia fuera.
    {
        std::vector<Vec3> P;
        std::vector<uint32_t> I;
        auto tri = [&](Vec3 a, Vec3 b, Vec3 c) {
            const Vec3 n = cross(b - a, c - a), centroid = (a + b + c) * (1.0f / 3.0f);
            if (dot(n, centroid - Vec3(0, -0.1f, 0)) < 0.0f) std::swap(b, c); // que mire hacia fuera
            const uint32_t i0 = uint32_t(P.size());
            P.push_back(a);
            P.push_back(b);
            P.push_back(c);
            I.insert(I.end(), {i0, i0 + 1, i0 + 2});
        };
        const Vec3 apex(0, 1, 0), bottom(0, -1, 0);
        for (int i = 0; i < 6; ++i) {
            const float a0 = float(i) * 1.0471976f, a1 = float(i + 1) * 1.0471976f;
            const Vec3 b0(std::cos(a0), -1, std::sin(a0)), b1(std::cos(a1), -1, std::sin(a1));
            const Vec3 t0(std::cos(a0), 0.55f, std::sin(a0)), t1(std::cos(a1), 0.55f, std::sin(a1));
            tri(b0, b1, t1);
            tri(b0, t1, t0);
            tri(t0, t1, apex);
            tri(b0, b1, bottom);
        }
        Mesh crystal;
        crystal.setTriangles(std::move(P), std::move(I), {});
        std::string err;
        crystalMesh = addMesh(crystal, err);
    }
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
    imagesFresh = true;
    writeImageDescriptors();
}

void GpuRenderer::destroyImages() {
    vk->destroyImage(colorImg);
    vk->destroyImage(depthImg);
    vk->destroyImage(motionImg);
    for (Buffer& r : reservoirs) vk->destroyBuffer(r);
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
    // Reservorios: el hueco i escribe en reservoirs[i] y lee los del otro hueco, que es el
    // fotograma anterior (los huecos se alternan).
    for (int i = 0; i < VkContext::kFramesInFlight; ++i) {
        VkDescriptorBufferInfo bi[2] = {{reservoirs[1 - i].buffer, 0, VK_WHOLE_SIZE},
                                        {reservoirs[i].buffer, 0, VK_WHOLE_SIZE}};
        VkWriteDescriptorSet wr[2]{};
        for (int k = 0; k < 2; ++k) {
            wr[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[k].dstSet = slots[i].set;
            wr[k].dstBinding = uint32_t(13 + k);
            wr[k].descriptorCount = 1;
            wr[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            wr[k].pBufferInfo = &bi[k];
        }
        vkUpdateDescriptorSets(vk->device, 2, wr, 0, nullptr);
    }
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

    // 1) Los objetos y las luces del escenario.
    const auto c0 = std::chrono::steady_clock::now();
    instances.clear();
    lights.clear();
    // Las mallas por índice: sus direcciones cambian al añadir otra (el vector crece).
    assets.teapot = meshLib.get(teapotMesh);
    assets.center = meshLib.get(centerMesh);
    for (int i = 0; i < 3; ++i) assets.grass[i] = meshLib.get(grassMesh[i]);
    assets.crystal = meshLib.get(crystalMesh);
    assets.interior = meshLib.get(interiorMesh[in.scenario == 4 ? 1 : 0]);
    assets.room = room;
    assets.moulds.clear();
    for (int i : mouldMesh) assets.moulds.push_back(meshLib.get(i));
    assets.city = city.moulds.empty() ? nullptr : &city;
    assets.library = &meshLib;
    assets.pavilion = meshLib.get(pavilionMesh);
    assets.windows = meshLib.get(windowsMesh);
    assets.tuft = meshLib.get(tuftMesh);
    assets.rock = meshLib.get(rockMesh);
    for (int i = 0; i < 3; ++i) {
        assets.trees[i] = meshLib.get(treeMesh[i]);
        assets.bushes[i] = meshLib.get(bushMesh[i]);
    }
    InstanceBuilder builder(instances, static_cast<ObjGPU*>(s.objs.mapped), sphereBlas, boxBlas);
    Scenario& scenario = *scenarios[std::clamp(in.scenario, 0, kScenarioCount - 1)];
    scenario.build(in, assets, builder, lights);
    lastInstances = instances.size();

    // 2) Las luces y su rejilla.
    const int lightCount = int(std::min<size_t>(lights.size(), kMaxLights));
    auto* lg = static_cast<LightGPU*>(s.lights.mapped);
    for (int i = 0; i < lightCount; ++i) {
        put(lg[i].pos, lights[size_t(i)].pos, lights[size_t(i)].bulbRadius);
        put(lg[i].color, lights[size_t(i)].color * in.look.lamps, lights[size_t(i)].range);
    }
    if (in.scenario == 5) s.lampCorner = citylights::write(lights, in.camera.pos, in.look.lamps, static_cast<EmitterGPU*>(s.lamps.mapped), static_cast<uint32_t*>(s.lightGrid.mapped));
    else lightgrid::write(lights, lightCount, static_cast<uint32_t*>(s.lightGrid.mapped));
    const VkDescriptorBufferInfo ei{in.scenario == 5 ? s.lamps.buffer : emitterBuf.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet ew{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    ew.dstSet = s.set;
    ew.dstBinding = 12;
    ew.descriptorCount = 1;
    ew.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    ew.pBufferInfo = &ei;
    vkUpdateDescriptorSets(vk->device, 1, &ew, 0, nullptr);
    cpuInstancesMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - c0).count();

    // 3) El cielo y los parámetros del fotograma.
    fillFrameUniform(cmd, in, s);

    // 4) Construir el TLAS y esperar a que termine antes de trazar.
    s.tlas.build(*vk, cmd, instances);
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
    if (scenario.sky()) sky.bakeRows(cmd);

    // 6) Un hilo por píxel, en grupos de 8x8.
    const ComputePipeline& rays = in.scenario == 5 ? cityPipe : scenario.interior() ? interiorPipe : pipe;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, rays.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, rays.layout, 0, 1, &s.set, 0, nullptr);
    vkCmdDispatch(cmd, (renderW + 7) / 8, (renderH + 7) / 8, 1);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queries, uint32_t(slotIndex * 4 + 2));
}


// El cielo de la hora: se recalcula cuando el sol se ha movido una décima de grado.
void GpuRenderer::updateAir(VkCommandBuffer cmd, Slot& s, float hour, bool& jump) {
    const Vec3 sun = Atmosphere::sunAt(hour);
    const bool first = airHour < 0;
    const float moved = first ? 9.0f : length(sun - air.sunDir);
    if (moved > 0.0015f) {
        atmosphere.compute(sun, Atmosphere::moonAt(hour), air);
        ++airVersion;
    }
    jump = moved > 0.12f; // siete grados de golpe: no es el reloj, es que lo han cambiado
    airHour = hour;
    if (s.airVersion == airVersion) return;
    s.airVersion = airVersion;
    std::memcpy(s.airData.mapped, air.sky.data(), air.sky.size() * sizeof(float));
    VkContext::imageBarrier(cmd, s.air.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy r{};
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.imageExtent = {Atmosphere::kWidth, Atmosphere::kHeight, 1};
    vkCmdCopyBufferToImage(cmd, s.airData.buffer, s.air.image, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    VkContext::imageBarrier(cmd, s.air.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
}

// Parámetros del fotograma (el uniform "Frame" del shader) y el horneado del cielo.
void GpuRenderer::fillFrameUniform(VkCommandBuffer cmd, const FrameInput& in, Slot& s) {
    FrameUBO u{};
    const Scenario& scenario = *scenarios[std::clamp(in.scenario, 0, kScenarioCount - 1)];
    const Camera &c = in.camera, &p = in.prevCamera;
    const Look& look = in.look;
    const bool clock = look.clock && scenario.sky();
    const bool night = in.night && !scenario.interior() && !clock;
    // ... y en el estudio lo es si el sol está bajo.
    const bool lowSun = scenario.interior() && scenario.sky() && (in.look.ownSun ? in.look.sunHeight < 9.0f : roomSunDir.y < 0.15f);
    const bool sunset = (scenario.sunset() || lowSun) && !night && !clock; // su "día" es un atardecer
    put(u.camPos, c.pos, c.tanHalfFovY);
    put(u.camFwd, c.forward, c.aspect);
    put(u.camRight, c.right, float(in.scenario)); // w = escenario
    put(u.camUp, c.up, in.gi ? 1.0f : 0.0f); // w = iluminación global
    put(u.prevPos, p.pos, p.tanHalfFovY);
    put(u.prevFwd, p.forward, p.aspect);
    put(u.prevRight, p.right, sunset ? 1.0f : 0.0f); // w = atardecer
    put(u.prevUp, p.up, 0);
    // De noche la luz direccional es la luna: más débil, azulada y desde otro sitio.
    const Vec3 moonDir = in.look.ownSun ? Vec3(std::cos(in.look.sunHeight * 0.01745329f) * std::cos(in.look.sunAzimuth * 0.01745329f), std::sin(in.look.sunHeight * 0.01745329f),
                                               std::cos(in.look.sunHeight * 0.01745329f) * std::sin(in.look.sunAzimuth * 0.01745329f))
                                        : normalize(Vec3(-0.8f, 0.35f, 0.3f));
    // El sol a ~59° de altura, desde el sureste: la sombra de cada techo cae casi entera debajo
    // de él (como a mediodía), y el interior de la caseta, abierta al norte, queda a la sombra.
    const float az = look.sunAzimuth * 0.01745329f, el = look.sunHeight * 0.01745329f;
    const Vec3 ownSun(std::cos(el) * std::cos(az), std::sin(el), std::cos(el) * std::sin(az));
    // Al atardecer, a unos 8° del horizonte y por detrás del edificio.
    const Vec3 sunDir = look.ownSun ? ownSun : scenario.interior() ? roomSunDir : sunset ? normalize(kSunsetDir) : normalize(Vec3(0.45f, 1.2f, 0.55f));
    const Vec3 sunLight = sunset ? Vec3(1.0f, 0.50f, 0.18f) * 4.2f : Vec3(1.0f, 0.93f, 0.82f) * 2.0f;
    put(u.sunTime, night ? moonDir : sunDir, in.scene.ocean.time);
    u.skyInfo[1] = float(emitterCount);
    bool jump = false;
    if (clock) updateAir(cmd, s, look.hour, jump);
    if (scenario.sky()) { // en el garaje no se ve: no se hornea
        const float clear = 1.0f - std::min(look.clouds, 1.0f) * (in.scenario == 5 ? 0.30f : 1.0f); // en la ciudad, un cielo de verano
        const bool changed = std::fabs(clear - sky.clear) > 0.02f;
        if (changed) sky.clear = clear;
        const Vec3 skySun = night ? moonDir : sunDir;
        // (Las nubes, más arriba, ven el sol todavía más rojo.)
        const Vec3 skyLight = night ? Vec3(0.10f, 0.12f, 0.20f) * 0.8f : sunset ? Vec3(1.0f, 0.34f, 0.13f) * 2.6f : sunLight;
        if (clock) {
            SkyBaker::Light l;
            l.clock = true;
            l.dir = air.sunDir.y > -0.05f ? air.sunDir : air.moonDir;
            const Vec3 dim(0.030f, 0.036f, 0.055f); // lo que dan de noche las estrellas y el propio aire
            l.color = air.cloudSun * look.sun + air.moon * 0.9f;
            l.sky = air.ambient * 1.9f + dim * air.night;
            l.horizon = air.horizon * 0.20f + dim * (0.5f * air.night);
            l.ground = (air.ambient * 0.25f + air.sun * (0.05f * std::max(air.sunDir.y, 0.0f))) + dim * (0.2f * air.night);
            l.phase = air.night;
            sky.update(cmd, l, jump || changed, in.scene.ocean.time);
            put(u.cloudNow, sky.currentTint(), 0);
            put(u.cloudBefore, sky.previousTint(), 0);
        } else {
            if (changed) sky.forget();
            sky.update(cmd, skySun, skyLight, night ? 1.0f : sunset ? -1.0f : 0.0f, in.scene.ocean.time);
            put(u.cloudNow, Vec3(1, 1, 1), 0);
            put(u.cloudBefore, Vec3(1, 1, 1), 0);
        }
        u.skyInfo[0] = sky.blend();
        u.skyInfo[2] = sky.currentAge();
        u.skyInfo[3] = sky.previousAge();
        // Las dos texturas de cielo que funde el raytracer (cambian al terminar cada horneado).
        VkDescriptorImageInfo ii[5] = {{sky.sampler(), sky.currentView(), VK_IMAGE_LAYOUT_GENERAL},
                                       {sky.sampler(), sky.previousView(), VK_IMAGE_LAYOUT_GENERAL},
                                       {sky.repeatSampler(), sky.seaView(), VK_IMAGE_LAYOUT_GENERAL},
                                       {sky.sampler(), sky.currentDistance(), VK_IMAGE_LAYOUT_GENERAL},
                                       {sky.sampler(), sky.previousDistance(), VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet w[5]{};
        for (int k = 0; k < 5; ++k) {
            w[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[k].dstSet = s.set;
            w[k].dstBinding = uint32_t(17 + k);
            w[k].descriptorCount = 1;
            w[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w[k].pImageInfo = &ii[k];
        }
        vkUpdateDescriptorSets(vk->device, 5, w, 0, nullptr);
    }
    if ((in.scenario == 0 || in.scenario == 5) && in.scene.ocean.amp > 0.0f) ocean.update(cmd, in.scene.ocean.time);
    // Sol algo cálido (la luz directa del sol es más amarilla que la del cielo, que es azul) y
    // luna tenue y fría.
    put(u.sunColor, night ? Vec3(0.10f, 0.12f, 0.20f) : sunLight, night ? 1.0f : 0.0f);
    for (int i = 0; i < 3; ++i) u.sunColor[i] *= look.sun;
    put(u.ambient, Vec3(look.bounce, look.bounce, look.bounce), 0);
    if (scenario.interior()) {
        put(u.sunTime, look.ownSun ? ownSun : roomSunDir, in.scene.ocean.time);
        // Al ponerse, su luz cruza más aire: más naranja y más débil.
        put(u.sunColor, (sunset ? Vec3(roomSun.x * 0.7f, roomSun.y * 0.42f, roomSun.z * 0.22f) : roomSun) * look.sun, 0);
        put(u.ambient, roomAmbient * look.bounce, roomSunRadius);
        if (room && room->hasRoom) {
            put(u.roomLo, room->roomLo, 0);
            put(u.roomHi, room->roomHi, scenario.sky() ? 1.0f : 0.0f);
        }
        if (in.scenario == 5) { // sin habitación: estos huecos llevan lo suyo
            put(u.roomLo, s.lampCorner, 0);
            put(u.roomHi, Vec3(look.city.wet, float(cityRelief), 0), 1);
        }
        const bool on = clock && in.night;
        if (look.lamps != roomLamps || on != lampsOn) {
            vkDeviceWaitIdle(vk->device);
            lampsOn = on;
            writeEmitters(look.lamps);
            if (glassLamp >= 0) { // el globo del techo, encendido
                float* m = meshLib.materialData(glassLamp);
                const float e = on ? 7.0f : 0.0f;
                m[8] = e;
                m[9] = 0.70f * e;
                m[10] = 0.40f * e;
                meshLib.materialsChanged();
            }
        }
    }
    if (clock) {
        // En el estudio la luz del sol vale cuatro veces más que en los demás escenarios.
        const float k = scenario.interior() ? 4.0f : 1.0f;
        const bool day = air.sunDir.y > -0.035f; // ... o la luna: entre medias no alumbra ninguno de los dos
        const Vec3 dim(0.030f, 0.036f, 0.055f);
        const Vec3 ambient = air.ambient + dim * air.night;
        put(u.sunTime, day ? air.sunDir : air.moonDir, in.scene.ocean.time);
        put(u.sunColor, (day ? air.sun : air.moon) * (k * look.sun), air.night);
        put(u.airSun, air.sunDir, 1);
        put(u.airMoon, air.moonDir, look.hour / 24.0f * 6.2831853f);
        const float peak = std::max({air.sun.x, air.sun.y, air.sun.z, 1e-3f});
        put(u.airSunColor, air.sun * (std::min(peak, 2.0f) / peak * 0.5f) * look.sun, k);
        put(u.airAmbient, ambient, 0);
        if (scenario.interior()) {
            // Las ventanas, respecto a la luz de media tarde con la que se ajustó la escena.
            const Vec3 ref(0.114f, 0.208f, 0.415f);
            const Vec3 warm = air.horizon * 0.10f + air.sun * (0.05f * std::max(air.sunDir.y, 0.0f)); // el sol rebota en el jardín
            const Vec3 refWarm(0.166f, 0.180f, 0.170f);
            const auto ratio = [](float a, float b) { return std::min(a / b, 2.0f); };
            const Vec3 t(ratio(ambient.x + warm.x, ref.x + refWarm.x), ratio(ambient.y + warm.y, ref.y + refWarm.y), ratio(ambient.z + warm.z, ref.z + refWarm.z));
            put(u.windowTint, t, 0);
            const float in01 = std::clamp((air.sun.x + air.sun.y) / 6.0f, 0.0f, 1.0f); // el sol que entra por la puerta
            const float lamps = lampsOn ? 0.055f : 0.0f;
            put(u.ambient, Vec3(roomAmbient.x * (0.65f * t.x + 0.35f * in01) + lamps, roomAmbient.y * (0.65f * t.y + 0.35f * in01) + 0.72f * lamps,
                                roomAmbient.z * (0.65f * t.z + 0.35f * in01) + 0.45f * lamps) * look.bounce, in.scenario == 5 ? 0.0030f : 0.0047f);
        }
    } else {
        put(u.airSunColor, Vec3(1, 1, 1), scenario.interior() && scenario.sky() ? 5.0f : 1.0f);
        put(u.windowTint, Vec3(1, 1, 1), 0);
    }
    u.roomLo[3] = lampsOn && clock ? 1.0f : 0.0f;
    u.lightInfo[0] = int32_t(std::min<size_t>(lights.size(), kMaxLights));
    u.p0[0] = in.jitterX;
    u.p0[1] = in.jitterY;
    u.p0[2] = 2.0f * c.tanHalfFovY / float(renderH) * in.footprint; // ángulo del ray cone por píxel
    // Distancia de la bruma (en el valle, lejos, para que el prado llegue hasta el horizonte).
    u.p0[3] = scenario.fogDistance(in);
    u.p1[0] = in.scene.ocean.amp;
    u.p1[1] = c.nearZ;
    u.p1[2] = c.farZ;
    u.size[0] = int32_t(renderW);
    u.size[1] = int32_t(renderH);
    u.size[2] = in.samplesPerPixel;
    u.size[3] = in.frameIndex;
    u.p1[3] = in.ambientOcclusion ? 1.0f : 0.0f;
    u.lightInfo[1] = in.normalMaps ? 1 : 0;
    // ReSTIR sólo con 1 rayo por píxel (el supermuestreo x4 se queda exacto, de referencia), y
    // la historia sólo si el fotograma anterior se hizo igual.
    const bool restir = in.restir && in.samplesPerPixel == 1;
    if (in.resetHistory) historyFrames = 0;
    u.lightInfo[2] = restir ? 1 : 0;
    u.lightInfo[3] = historyFrames > 0 ? 1 : 0;
    ++historyFrames;
    shownSun = Vec3(u.sunTime[0], u.sunTime[1], u.sunTime[2]);
    std::memcpy(s.ubo.mapped, &u, sizeof u);
}

void GpuRenderer::markPostProcessDone(VkCommandBuffer cmd) {
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, queries, uint32_t(currentSlot * 4 + 3));
}

void GpuRenderer::destroy() {
    if (!vk) return;
    vkDeviceWaitIdle(vk->device);
    for (Slot& s : slots) {
        s.tlas.destroy(*vk);
        vk->destroyBuffer(s.objs);
        vk->destroyImage(s.air);
        vk->destroyBuffer(s.airData);
        vk->destroyBuffer(s.ubo);
        vk->destroyBuffer(s.lights);
        vk->destroyBuffer(s.lightGrid);
        vk->destroyBuffer(s.lamps);
    }
    destroyImages();
    destroyAccel(*vk, sphereBlas);
    destroyAccel(*vk, boxBlas);
    vk->destroyBuffer(boxVertices);
    vk->destroyBuffer(boxIndices);
    meshLib.destroy();
    sky.destroy();
    ocean.destroy();
    vkDestroyQueryPool(vk->device, queries, nullptr);
    pipe.destroy(vk->device);
    interiorPipe.destroy(vk->device);
    cityPipe.destroy(vk->device);
    vk->destroyBuffer(emitterBuf);
    vkDestroyDescriptorPool(vk->device, pool, nullptr);
    vkDestroyDescriptorSetLayout(vk->device, setLayout, nullptr);
    vk = nullptr;
}
