#include "renderer.h"
#include "textures.h"

#include <chrono>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

#ifndef RT_SHADER_PATH
#define RT_SHADER_PATH "raytrace.spv"
#endif
#ifndef RT_CLOUDS_SHADER_PATH
#define RT_CLOUDS_SHADER_PATH "clouds.spv"
#endif

static constexpr uint32_t kMaxObjects = 1u << 18;
static constexpr int kMaterialFloats = 28; // "struct Material" del shader: 7 vec4

// Mismo formato que "struct Obj" del shader (std430).
struct ObjGPU {
    float albedoRefl[4];
    uint32_t info[4];  // x = tipo, y = semilla de textura, z = material, w = primer triángulo (mallas)
    float prev[3][4];  // transformación objeto->mundo del fotograma anterior
    float extra[4];    // x = radio envolvente (ray cone y filtrado de texturas)
};
static_assert(sizeof(ObjGPU) == 96, "ObjGPU debe coincidir con el shader");

// Mismo formato que el uniform "Frame" del shader (std140: todo vec4).
// Las luces van en un buffer aparte (no en el uniform): con los farolillos pueden ser cientos.
static constexpr int kMaxLights = 1024;
// Rejilla de luces: el plano xz de -40 a 40 en celdas de 4x4. Cada celda guarda la lista de
// luces cuyo alcance la toca, y cada punto sólo mira las de su celda (con 300 farolillos, unas
// 20 en vez de 307). Fuera de la rejilla no llega ninguna luz. Mismos valores en el shader.
static constexpr int kGridN = 20;
static constexpr float kGridCell = 4.0f, kGridOrigin = -40.0f;
static constexpr size_t kGridMaxEntries = 65536;
struct LightGPU {
    float pos[4];   // xyz, w = radio de la bombilla
    float color[4]; // rgb = color x intensidad, w = alcance
};
struct FrameUBO {
    float camPos[4], camFwd[4], camRight[4], camUp[4];
    float prevPos[4], prevFwd[4], prevRight[4], prevUp[4];
    float sunTime[4];
    float p0[4];
    float p1[4];
    int32_t size[4];
    float sunColor[4];            // rgb = luz del sol o de la luna, w = noche
    int32_t lightInfo[4];         // x = número de luces
    float skyInfo[4];             // x = cuánto de la textura de cielo nueva (frente a la anterior)
};

// ---------------------------------------------------------------- la plataforma y sus luces
//
// Una losa de 10x10 de mosaico en el centro del mar, con una farola en cada esquina y tres
// farolillos de colores flotando alrededor. Todo son instancias del mismo BLAS de caja que
// las esferas: el shader decide si es una caja o una esfera según el tipo del objeto.
static constexpr float kPlatformHalf = 8.0f;  // 16x16: el coche en el centro y zonas techadas alrededor
static constexpr float kPlatformTop = 0.8f;    // por encima de las olas más altas
static constexpr float kPlatformBottom = -0.6f; // hundida en el agua

// ---------------------------------------------------------------- zonas techadas
//
// Alrededor del coche, tres zonas con techo para ver cómo se iluminan los rincones a la sombra:
//   - Pérgola noroeste: techo de madera sobre 4 columnas, con una lámpara colgante dentro.
//   - Pérgola noreste: igual, SIN luz: bajo el techo sólo llega la luz ambiente.
//   - Caseta sur: paredes por tres lados y techo, abierta hacia el centro, con lámpara dentro.
// Son cajas (el BLAS de caja en triángulos), de material liso.
struct PlatformBox {
    Vec3 center, half, albedo;
    float refl;
};
static std::vector<PlatformBox> platformStructures() {
    const float top = kPlatformTop;
    const Vec3 wood(0.26f, 0.15f, 0.08f), column(0.72f, 0.70f, 0.66f), plaster(0.76f, 0.72f, 0.64f),
        concrete(0.50f, 0.50f, 0.48f);
    std::vector<PlatformBox> B;
    // Pérgolas: x de 2.0 a 7.6 (y su espejo), z de -7.6 a -3.6; techo a 2.7 sobre el suelo.
    for (float sx : {-1.0f, 1.0f}) {
        const float cx = sx * 4.8f, cz = -5.6f;
        B.push_back({Vec3(cx, top + 2.7f, cz), Vec3(2.9f, 0.09f, 2.1f), wood, 0.0f}); // madera mate
        for (float ox : {-2.6f, 2.6f})
            for (float oz : {-1.8f, 1.8f})
                B.push_back({Vec3(cx + ox, top + 1.31f, cz + oz), Vec3(0.09f, 1.31f, 0.09f), column, 0.05f});
    }
    // Caseta: x de -3.2 a 3.2, z de 4.2 a 7.6, abierta hacia -z (el centro).
    B.push_back({Vec3(0.0f, top + 1.4f, 7.5f), Vec3(3.2f, 1.4f, 0.1f), plaster, 0.03f});   // fondo
    B.push_back({Vec3(-3.1f, top + 1.4f, 5.9f), Vec3(0.1f, 1.4f, 1.7f), plaster, 0.03f});  // lados
    B.push_back({Vec3(3.1f, top + 1.4f, 5.9f), Vec3(0.1f, 1.4f, 1.7f), plaster, 0.03f});
    B.push_back({Vec3(0.0f, top + 2.9f, 5.9f), Vec3(3.4f, 0.1f, 1.9f), concrete, 0.03f}); // techo
    return B;
}

// Las luces en el instante t: las 4 farolas son fijas (en los huecos que dejan las zonas
// techadas); los farolillos de colores giran despacio alrededor de la plataforma y suben y
// bajan con las olas; las lámparas de la pérgola y la caseta cuelgan de sus techos.
//
// Con lanterns > 0, además, ese número de farolillos pequeños de papel flotando en el mar
// alrededor de la plataforma (un anillo de 12 a 30 de radio), cada uno con su color cálido:
// la escena con muchas luces, donde ReSTIR sí compensa.
static uint32_t hashU(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return x;
}
static float hash01(uint32_t x) { return float(hashU(x) >> 8) * (1.0f / 16777216.0f); }

static std::vector<PointLight> platformLights(float t, const Ocean& oc, int lanterns) {
    std::vector<PointLight> L;
    const float lampY = kPlatformTop + 2.2f + 0.12f;
    const Vec3 posts[4] = {Vec3(-7.3f, 0, 0.5f), Vec3(7.3f, 0, 0.5f), Vec3(-7.2f, 0, 7.2f), Vec3(7.2f, 0, 7.2f)};
    for (const Vec3& p : posts)
        L.push_back({Vec3(p.x, lampY, p.z), 0.14f, Vec3(1.0f, 0.72f, 0.42f) * 9.0f, 18.0f});
    const Vec3 colors[3] = {Vec3(0.3f, 0.8f, 1.0f), Vec3(1.0f, 0.3f, 0.75f), Vec3(0.5f, 1.0f, 0.4f)};
    for (int i = 0; i < 3; ++i) {
        float a = float(i) * 2.0944f + 0.15f * t;
        float x = std::cos(a) * 10.5f, z = std::sin(a) * 10.5f;
        float y = ocean::height(x, z, oc) + 0.9f + 0.15f * std::sin(1.7f * t + float(i));
        L.push_back({Vec3(x, y, z), 0.22f, colors[i] * 3.5f, 14.0f});
    }
    // Lámparas de interior (pérgola noroeste y caseta), colgadas a 0.35 bajo el techo.
    const Vec3 lamp(1.0f, 0.75f, 0.45f);
    L.push_back({Vec3(-4.8f, kPlatformTop + 2.7f - 0.09f - 0.35f, -5.6f), 0.09f, lamp * 3.0f, 8.0f, true});
    L.push_back({Vec3(0.0f, kPlatformTop + 2.9f - 0.1f - 0.35f, 5.9f), 0.09f, lamp * 3.0f, 8.0f, true});
    const Vec3 warm[5] = {Vec3(1.0f, 0.55f, 0.2f), Vec3(1.0f, 0.35f, 0.12f), Vec3(1.0f, 0.8f, 0.35f),
                          Vec3(1.0f, 0.45f, 0.45f), Vec3(0.95f, 0.65f, 0.3f)};
    for (int i = 0; i < lanterns && int(L.size()) < kMaxLights; ++i) {
        const uint32_t k = uint32_t(i) * 4u;
        // Repartidos uniformemente por el anillo (radio con raíz para que la densidad sea igual).
        float r = std::sqrt(144.0f + hash01(k) * (30.0f * 30.0f - 144.0f)), a = hash01(k + 1) * 6.2831853f;
        float x = std::cos(a) * r, z = std::sin(a) * r;
        float y = ocean::height(x, z, oc) + 0.3f + 0.06f * std::sin(1.3f * t + 6.2831853f * hash01(k + 2));
        L.push_back({Vec3(x, y, z), 0.11f, warm[hashU(k + 3) % 5u] * 1.6f, 6.0f});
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

// Postura del modelo del centro: de pie sobre la plataforma, girando despacio como en un
// escaparate, y escalado para que su lado largo mida 6.2 (la plataforma mide 10).
static MeshInstance centerPose(const Vec3& bmin, const Vec3& bmax, float t, float top) {
    MeshInstance mi;
    const Vec3 size = bmax - bmin;
    mi.scale = 6.2f / std::max(size.x, size.z);
    mi.pivot = Vec3(0.5f * (bmin.x + bmax.x), bmin.y, 0.5f * (bmin.z + bmax.z));
    mi.pos = Vec3(0, top, 0);
    mi.yaw = 0.25f * t;
    mi.boundRadius = 0.5f * mi.scale * length(size);
    return mi;
}

// ---------------------------------------------------------------- escenario 1: el valle
//
// Un valle de pasto al estilo "Frutiger Aero" (la estética de los fondos de escritorio de
// mediados de los 2000): prado verde vivo, cielo azul con nubes, y cosas de cristal brillante:
// burbujas iridiscentes flotando, racimos de cristales aguamarina en las laderas y el coche
// sobre una plataforma blanca con cuatro pilares de cristal. De noche, orbes de luz alrededor.
static constexpr float kValleyTop = 0.5f, kValleyBottom = -0.3f, kValleyHalf = 6.0f;

// Altura del terreno: llano en el centro (donde va la plataforma) y colinas alrededor. La
// misma fórmula que valleyHeight() del shader (allí se traza; aquí, para posar cosas encima).
static float valleyHeight(float x, float z) {
    auto smooth = [](float a, float b, float v) {
        float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    const float r = std::sqrt(x * x + z * z);
    const float rim = smooth(14.0f, 70.0f, r);
    const float hills = 5.0f + 3.0f * std::sin(x * 0.035f + 0.7f) * std::sin(z * 0.029f + 1.9f);
    const float roll = 0.45f * std::sin(x * 0.11f + 0.3f) * std::sin(z * 0.09f + 1.1f);
    return rim * hills + smooth(8.0f, 20.0f, r) * (roll + 0.45f);
}

// Caja girada: yaw alrededor de y y luego inclinada tilt alrededor de x (los cristales).
static void rotatedBox(const Vec3& c, const Vec3& half, float yaw, float tilt, float m[3][4]) {
    const float cy = std::cos(yaw), sy = std::sin(yaw), ct = std::cos(tilt), st = std::sin(tilt);
    // R = Ry(yaw) · Rx(tilt); columnas escaladas por half.
    const float R[3][3] = {{cy, sy * st, sy * ct}, {0, ct, -st}, {-sy, cy * st, cy * ct}};
    for (int i = 0; i < 3; ++i) {
        m[i][0] = R[i][0] * half.x;
        m[i][1] = R[i][1] * half.y;
        m[i][2] = R[i][2] * half.z;
    }
    m[0][3] = c.x;
    m[1][3] = c.y;
    m[2][3] = c.z;
}

// Orbes de luz que giran despacio alrededor de la plataforma (sólo de noche).
static std::vector<PointLight> valleyLights(float t) {
    std::vector<PointLight> L;
    const Vec3 colors[3] = {Vec3(0.4f, 0.9f, 1.0f), Vec3(0.9f, 0.95f, 1.0f), Vec3(0.5f, 1.0f, 0.6f)};
    for (int i = 0; i < 6; ++i) {
        float a = float(i) * 1.0472f + 0.12f * t;
        float y = 2.6f + 0.4f * std::sin(0.9f * t + float(i) * 1.7f);
        L.push_back({Vec3(std::cos(a) * 8.5f, y, std::sin(a) * 8.5f), 0.18f, colors[i % 3] * 4.0f, 14.0f});
    }
    return L;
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
    constexpr uint32_t kBindings = 19;
    VkDescriptorSetLayoutBinding b[kBindings]{};
    const VkDescriptorType types[kBindings] = {
        VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
    for (uint32_t i = 0; i < kBindings; ++i) {
        b[i].binding = i;
        b[i].descriptorType = types[i];
        b[i].descriptorCount = 1;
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
                                     {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8}};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = VkContext::kFramesInFlight;
    pci.poolSizeCount = 5;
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
        s.lights = vk->createBuffer(sizeof(LightGPU) * kMaxLights, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
        VkDescriptorBufferInfo li{s.lights.buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet lw{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        lw.dstSet = s.set;
        lw.dstBinding = 15;
        lw.descriptorCount = 1;
        lw.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        lw.pBufferInfo = &li;
        vkUpdateDescriptorSets(vk->device, 1, &lw, 0, nullptr);
        s.lightGrid = vk->createBuffer((size_t(kGridN) * kGridN * 2 + kGridMaxEntries) * 4,
                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
        VkDescriptorBufferInfo gi{s.lightGrid.buffer, 0, VK_WHOLE_SIZE};
        lw.dstBinding = 16;
        lw.pBufferInfo = &gi;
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
    // Muestreador de las texturas: bilineal entre texels y lineal entre niveles de mip
    // (trilineal), repitiendo la textura fuera de [0, 1].
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.maxLod = VK_LOD_CLAMP_NONE;
    VK_CHECK(vkCreateSampler(vk->device, &sci, nullptr, &sampler));
    initSky();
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
        grassMeshes[variant] = addMesh(patch, err);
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
    return true;
}

void GpuRenderer::writeMeshDescriptors() {
    for (Slot& s : slots) {
        VkDescriptorBufferInfo bi[4] = {{cornerNormalBuf.buffer, 0, VK_WHOLE_SIZE},
                                        {cornerUVBuf.buffer, 0, VK_WHOLE_SIZE},
                                        {triInfoBuf.buffer, 0, VK_WHOLE_SIZE},
                                        {materialBuf.buffer, 0, VK_WHOLE_SIZE}};
        VkDescriptorBufferInfo ti{cornerTangentBuf.buffer, 0, VK_WHOLE_SIZE};
        VkDescriptorImageInfo ii[2] = {{sampler, colorTex.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {sampler, normalTex.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        // Bindings 6..12: normales, UVs, info de triángulos, materiales, texturas de color,
        // tangentes, mapas de normales.
        VkWriteDescriptorSet wr[7]{};
        for (int i = 0; i < 7; ++i) {
            wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[i].dstSet = s.set;
            wr[i].dstBinding = uint32_t(6 + i);
            wr[i].descriptorCount = 1;
            const bool image = i == 4 || i == 6;
            wr[i].descriptorType = image ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        }
        for (int i = 0; i < 4; ++i) wr[i].pBufferInfo = &bi[i];
        wr[4].pImageInfo = &ii[0];
        wr[5].pBufferInfo = &ti;
        wr[6].pImageInfo = &ii[1];
        vkUpdateDescriptorSets(vk->device, 7, wr, 0, nullptr);
    }
}

void GpuRenderer::setMesh(const Mesh& mesh) {
    std::string err;
    teapotMesh = addMesh(mesh, err);
}

bool GpuRenderer::setCenterModel(const Mesh& mesh, std::string& error) {
    centerMesh = addMesh(mesh, error);
    return centerMesh >= 0;
}

int GpuRenderer::addMesh(const Mesh& mesh, std::string& error) {
    vkDeviceWaitIdle(vk->device);
    MeshGPU g;
    // Posiciones e índices: sólo para construir el BLAS (el hardware los recorre solo).
    const auto& P = mesh.positions();
    // Reordenar los triángulos: primero los opacos y al final los de cristal, con todos sus
    // datos por esquina y por triángulo.
    const auto& mats = mesh.materials();
    auto isGlass = [&](int m) { return m >= 0 && mats[size_t(m)].transmission > 0.0f; };
    const auto& TM0 = mesh.triangleMaterials();
    std::vector<uint32_t> order;
    for (int pass = 0; pass < 2; ++pass)
        for (uint32_t t = 0; t < TM0.size(); ++t)
            if (isGlass(TM0[t]) == (pass == 1)) order.push_back(t);
    uint32_t solidCount = 0;
    while (solidCount < order.size() && !isGlass(TM0[order[solidCount]])) ++solidCount;
    std::vector<uint32_t> I(order.size() * 3);
    std::vector<Vec3> N(order.size() * 3);
    std::vector<float> UV(order.size() * 6), TG(order.size() * 12);
    std::vector<int> TM(order.size());
    for (size_t k = 0; k < order.size(); ++k) {
        const size_t t = order[k];
        TM[k] = TM0[t];
        for (size_t c = 0; c < 3; ++c) {
            I[3 * k + c] = mesh.indices()[3 * t + c];
            N[3 * k + c] = mesh.cornerNormals()[3 * t + c];
            for (size_t j = 0; j < 2; ++j) UV[6 * k + 2 * c + j] = mesh.cornerUVs()[6 * t + 2 * c + j];
            for (size_t j = 0; j < 4; ++j) TG[12 * k + 4 * c + j] = mesh.cornerTangents()[12 * t + 4 * c + j];
        }
    }
    std::vector<float> pos(P.size() * 3);
    for (size_t i = 0; i < P.size(); ++i) {
        pos[3 * i] = P[i].x; pos[3 * i + 1] = P[i].y; pos[3 * i + 2] = P[i].z;
    }
    const VkBufferUsageFlags asInput =
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    g.vertices = vk->createBuffer(pos.size() * 4, asInput, false);
    vk->upload(g.vertices, pos.data(), pos.size() * 4);
    const uint32_t glassCount = uint32_t(order.size()) - solidCount;
    if (solidCount) {
        g.indices = vk->createBuffer(size_t(solidCount) * 12, asInput, false);
        vk->upload(g.indices, I.data(), size_t(solidCount) * 12);
        g.blas = buildBlasTriangles(*vk, g.vertices, uint32_t(P.size()), g.indices, solidCount);
    }
    if (glassCount) {
        g.glassIndices = vk->createBuffer(size_t(glassCount) * 12, asInput, false);
        vk->upload(g.glassIndices, I.data() + size_t(solidCount) * 3, size_t(glassCount) * 12);
        g.glassBlas = buildBlasTriangles(*vk, g.vertices, uint32_t(P.size()), g.glassIndices, glassCount);
    }
    g.bmin = mesh.boundsMin();
    g.bmax = mesh.boundsMax();
    g.firstTriangle = uint32_t(allTriMat.size());
    g.firstGlassTriangle = g.firstTriangle + solidCount;

    // Materiales: sus texturas pasan a ser capas del array de texturas.
    const int firstMat = int(allMaterials.size() / kMaterialFloats);
    for (const Mesh::Material& m : mesh.materials()) {
        float layer = -1.0f;
        if (!m.texture.empty() || !m.textureData.empty()) {
            RgbaImage img;
            std::string e;
            const bool ok = m.textureData.empty() ? loadTga(m.texture, img, e)
                                                  : decodePng(m.textureData.data(), m.textureData.size(), img, e);
            if (ok) {
                layer = float(textures.size());
                textures.push_back(std::move(img));
            } else {
                error += m.name + ": " + e + "\n"; // sin textura: se queda con su color difuso
            }
        }
        float normalLayer = -1.0f;
        if (!m.normalTextureData.empty() && m.normalScale != 0.0f) {
            RgbaImage img;
            std::string e;
            if (decodePng(m.normalTextureData.data(), m.normalTextureData.size(), img, e)) {
                normalLayer = float(normalMaps.size());
                normalMaps.push_back(std::move(img));
            } else {
                error += m.name + " (normales): " + e + "\n";
            }
        }
        const float* bu = m.baseUV;
        const float* nu = m.normalUV;
        const float mat[kMaterialFloats] = {m.kd.x, m.kd.y, m.kd.z, layer,
                                            m.reflectivity, normalLayer, m.normalScale, m.clearcoat ? 1.0f : 0.0f,
                                            m.emission.x, m.emission.y, m.emission.z, m.transmission > 0 ? 1.0f : 0.0f,
                                            bu[0], bu[1], bu[2], 0,
                                            bu[3], bu[4], bu[5], 0,
                                            nu[0], nu[1], nu[2], 0,
                                            nu[3], nu[4], nu[5], 0};
        allMaterials.insert(allMaterials.end(), mat, mat + kMaterialFloats);
    }
    // Por esquina: normal y UV. Por triángulo: material, y cuánto mide su textura respecto a
    // su superficie (para elegir el nivel de mip; ver el shader).
    for (size_t c = 0; c < N.size(); ++c) {
        const float n[4] = {N[c].x, N[c].y, N[c].z, 0};
        allNormals.insert(allNormals.end(), n, n + 4);
    }
    allUVs.insert(allUVs.end(), UV.begin(), UV.end());
    allTangents.insert(allTangents.end(), TG.begin(), TG.end());
    for (size_t t = 0; t < TM.size(); ++t) {
        allTriMat.push_back(TM[t] >= 0 ? firstMat + TM[t] : -1);
        const Vec3 &a = P[I[3 * t]], &b = P[I[3 * t + 1]], &c = P[I[3 * t + 2]];
        const float area = 0.5f * length(cross(b - a, c - a));
        const float* u = &UV[6 * t];
        const float uvArea = 0.5f * std::fabs((u[2] - u[0]) * (u[5] - u[1]) - (u[4] - u[0]) * (u[3] - u[1]));
        allTriLod.push_back(area > 0 && uvArea > 0 ? 0.5f * std::log2(uvArea / area) : -20.0f);
    }
    meshes.push_back(g);
    uploadMeshData();
    return int(meshes.size()) - 1;
}

void GpuRenderer::uploadMeshData() {
    vkDeviceWaitIdle(vk->device);
    for (Buffer* b : {&cornerNormalBuf, &cornerUVBuf, &triInfoBuf, &materialBuf, &cornerTangentBuf})
        vk->destroyBuffer(*b);
    // Info por triángulo, intercalada: (material, base del mip).
    std::vector<uint32_t> tri(allTriMat.size() * 2);
    for (size_t t = 0; t < allTriMat.size(); ++t) {
        tri[2 * t] = uint32_t(allTriMat[t]);
        std::memcpy(&tri[2 * t + 1], &allTriLod[t], 4);
    }
    auto make = [&](Buffer& buf, const void* data, size_t bytes) {
        buf = vk->createBuffer(std::max<size_t>(bytes, 16),
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
        if (bytes) vk->upload(buf, data, bytes);
    };
    make(cornerNormalBuf, allNormals.data(), allNormals.size() * 4);
    make(cornerUVBuf, allUVs.data(), allUVs.size() * 4);
    make(triInfoBuf, tri.data(), tri.size() * 4);
    make(materialBuf, allMaterials.data(), allMaterials.size() * 4);
    make(cornerTangentBuf, allTangents.data(), allTangents.size() * 4);
    uploadTextureArray(textures, true, colorTex);
    uploadTextureArray(normalMaps, false, normalTex);
    writeMeshDescriptors();
}

// sRGB <-> lineal, para hacer las medias de los mips en el espacio correcto (si se promedian
// los valores sRGB tal cual, los mips salen más oscuros de lo que deberían).
static float srgbToLinear(uint8_t c) {
    float x = c / 255.0f;
    return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
}
static uint8_t linearToSrgb(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    float y = x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f;
    return uint8_t(std::lround(y * 255.0f));
}

// Todas las texturas en una sola imagen con varias capas (un "array de texturas"): así el
// shader elige la textura con un número, sin tener que cambiar de descriptor. Todas las capas
// tienen que medir lo mismo, así que las más pequeñas se reescalan a la mayor. Cada capa lleva
// su cadena de mipmaps, calculada aquí en la CPU.
void GpuRenderer::destroyTextureArray(TexArray& t) {
    if (t.view) vkDestroyImageView(vk->device, t.view, nullptr);
    if (t.image) vkDestroyImage(vk->device, t.image, nullptr);
    if (t.memory) vkFreeMemory(vk->device, t.memory, nullptr);
    t = TexArray{};
}

void GpuRenderer::uploadTextureArray(const std::vector<RgbaImage>& textures, bool srgb, TexArray& out) {
    destroyTextureArray(out);
    // Sin texturas, una capa de 1x1: blanca (color) o "normal sin tocar" (0.5, 0.5, 1).
    const float empty[4] = {srgb ? 1.0f : 0.5f, srgb ? 1.0f : 0.5f, 1.0f, 1.0f};

    uint32_t W = 1, H = 1;
    for (const RgbaImage& t : textures) {
        W = std::max(W, t.width);
        H = std::max(H, t.height);
    }
    const uint32_t layers = std::max<uint32_t>(1, uint32_t(textures.size()));
    uint32_t mips = 1;
    while ((std::max(W, H) >> mips) > 0) ++mips;

    std::vector<uint8_t> data;
    std::vector<VkBufferImageCopy> regions;
    for (uint32_t l = 0; l < layers; ++l) {
        // Nivel 0, en lineal (si no hay texturas, una capa blanca de 1x1).
        std::vector<float> lin(size_t(W) * H * 4);
        for (size_t i = 0; i < size_t(W) * H; ++i)
            for (int c = 0; c < 4; ++c) lin[4 * i + c] = empty[c];
        if (l < textures.size()) {
            // Reescalar a W x H con interpolación bilineal, repitiendo la textura en los bordes
            // (casi todas se usan en mosaico).
            const RgbaImage& t = textures[l];
            auto texel = [&](int x, int y, int c) {
                x = ((x % int(t.width)) + int(t.width)) % int(t.width);
                y = ((y % int(t.height)) + int(t.height)) % int(t.height);
                uint8_t v = t.pixels[4 * (size_t(y) * t.width + size_t(x)) + size_t(c)];
                return (srgb && c < 3) ? srgbToLinear(v) : v / 255.0f;
            };
            for (uint32_t y = 0; y < H; ++y)
                for (uint32_t x = 0; x < W; ++x) {
                    const float fx = (x + 0.5f) * float(t.width) / float(W) - 0.5f;
                    const float fy = (y + 0.5f) * float(t.height) / float(H) - 0.5f;
                    const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
                    const float ax = fx - float(x0), ay = fy - float(y0);
                    float* q = &lin[4 * (size_t(y) * W + x)];
                    for (int c = 0; c < 4; ++c)
                        q[c] = (texel(x0, y0, c) * (1 - ax) + texel(x0 + 1, y0, c) * ax) * (1 - ay) +
                               (texel(x0, y0 + 1, c) * (1 - ax) + texel(x0 + 1, y0 + 1, c) * ax) * ay;
                }
        }
        uint32_t w = W, h = H;
        for (uint32_t m = 0; m < mips; ++m) {
            VkBufferImageCopy r{};
            r.bufferOffset = data.size();
            r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, l, 1};
            r.imageExtent = {w, h, 1};
            regions.push_back(r);
            for (size_t i = 0; i < size_t(w) * h; ++i) {
                for (int c = 0; c < 3; ++c)
                    data.push_back(srgb ? linearToSrgb(lin[4 * i + c])
                                        : uint8_t(std::lround(std::clamp(lin[4 * i + c], 0.0f, 1.0f) * 255.0f)));
                data.push_back(uint8_t(std::lround(std::clamp(lin[4 * i + 3], 0.0f, 1.0f) * 255.0f)));
            }
            // Siguiente nivel: media de cada bloque de 2x2.
            const uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
            std::vector<float> next(size_t(nw) * nh * 4, 0.0f);
            for (uint32_t y = 0; y < nh; ++y)
                for (uint32_t x = 0; x < nw; ++x)
                    for (uint32_t dy = 0; dy < 2; ++dy)
                        for (uint32_t dx = 0; dx < 2; ++dx) {
                            const uint32_t sx = std::min(w - 1, 2 * x + dx), sy = std::min(h - 1, 2 * y + dy);
                            for (int c = 0; c < 4; ++c)
                                next[4 * (size_t(y) * nw + x) + c] += 0.25f * lin[4 * (size_t(sy) * w + sx) + c];
                        }
            lin.swap(next);
            w = nw;
            h = nh;
        }
    }

    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    ci.extent = {W, H, 1};
    ci.mipLevels = mips;
    ci.arrayLayers = layers;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VK_CHECK(vkCreateImage(vk->device, &ci, nullptr, &out.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(vk->device, out.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = vk->findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK_CHECK(vkAllocateMemory(vk->device, &ai, nullptr, &out.memory));
    VK_CHECK(vkBindImageMemory(vk->device, out.image, out.memory, 0));
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = out.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vi.format = ci.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, layers};
    VK_CHECK(vkCreateImageView(vk->device, &vi, nullptr, &out.view));

    // Copiar desde un buffer intermedio visible por la CPU.
    Buffer staging = vk->createBuffer(data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
    std::memcpy(staging.mapped, data.data(), data.size());
    VkCommandBuffer cmd = vk->beginOneShot();
    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ib.image = out.image;
    ib.subresourceRange = vi.subresourceRange;
    ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ib.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    ib.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &ib);
    vkCmdCopyBufferToImage(cmd, staging.buffer, out.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           uint32_t(regions.size()), regions.data());
    ib.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    ib.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    ib.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    ib.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &ib);
    vk->endOneShot(cmd);
    vk->destroyBuffer(staging);
}

// ---------------------------------------------------------------- cielo horneado
void GpuRenderer::initSky() {
    // Tres texturas de 4096x512 (RGBA16F: luz dispersada por las nubes y transmitancia).
    VkCommandBuffer cmd = vk->beginOneShot();
    for (Image& img : skyImg) {
        img = vk->createImage(kSkyW, kSkyH, VK_FORMAT_R16G16B16A16_SFLOAT,
                              VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        VkContext::imageBarrier(cmd, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    }
    vk->endOneShot(cmd);
    // Muestreo bilineal; en horizontal (el acimut) da la vuelta, en vertical no.
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK_CHECK(vkCreateSampler(vk->device, &sci, nullptr, &skySampler));
    // Pipeline del horneado: una imagen de salida y parámetros por push constants.
    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 1;
    lci.pBindings = &b;
    VK_CHECK(vkCreateDescriptorSetLayout(vk->device, &lci, nullptr, &cloudSetLayout));
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = 3;
    pci.poolSizeCount = 1;
    pci.pPoolSizes = &ps;
    VK_CHECK(vkCreateDescriptorPool(vk->device, &pci, nullptr, &cloudPool));
    VkDescriptorSetLayout layouts[3] = {cloudSetLayout, cloudSetLayout, cloudSetLayout};
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = cloudPool;
    ai.descriptorSetCount = 3;
    ai.pSetLayouts = layouts;
    VK_CHECK(vkAllocateDescriptorSets(vk->device, &ai, cloudSets));
    for (int i = 0; i < 3; ++i) {
        VkDescriptorImageInfo ii{VK_NULL_HANDLE, skyImg[i].view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = cloudSets[i];
        w.dstBinding = 0;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        w.pImageInfo = &ii;
        vkUpdateDescriptorSets(vk->device, 1, &w, 0, nullptr);
    }
    std::vector<uint32_t> code = readSpirv(RT_CLOUDS_SHADER_PATH);
    VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smci.codeSize = code.size() * 4;
    smci.pCode = code.data();
    VkShaderModule module;
    VK_CHECK(vkCreateShaderModule(vk->device, &smci, nullptr, &module));
    VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 48};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &cloudSetLayout;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pr;
    VK_CHECK(vkCreatePipelineLayout(vk->device, &plci, nullptr, &cloudPipeLayout));
    VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpci.stage.module = module;
    cpci.stage.pName = "main";
    cpci.layout = cloudPipeLayout;
    VK_CHECK(vkCreateComputePipelines(vk->device, VK_NULL_HANDLE, 1, &cpci, nullptr, &cloudPipe));
    vkDestroyShaderModule(vk->device, module, nullptr);
}

// Hornea el cielo con nubes. Normalmente sólo kSkyRowsPerFrame filas por fotograma de la
// textura que se está calculando (con el viento de cuando empezó): cuando está completa pasa a
// ser la actual, la actual pasa a ser la anterior, y el raytracer funde de una a otra mientras
// se calcula la siguiente, así que las nubes se mueven sin saltos. Si cambia el sol (día /
// noche), se hornea entera en este mismo fotograma y sustituye a las dos: la luz de las nubes
// nunca queda desfasada con la del sol.
void GpuRenderer::bakeSky(VkCommandBuffer cmd, const Vec3& sunDir, const Vec3& sunColor, bool night, float time) {
    struct Push {
        float sunDir[4], sunColor[4];
        int32_t rows[4];
    };
    auto dispatchRows = [&](int target, uint32_t row0, uint32_t rows, float t) {
        Push pc{{sunDir.x, sunDir.y, sunDir.z, night ? 1.0f : 0.0f},
                {sunColor.x, sunColor.y, sunColor.z, t},
                {int32_t(row0), int32_t(rows), int32_t(kSkyW), int32_t(kSkyH)}};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudPipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudPipeLayout, 0, 1, &cloudSets[target], 0,
                                nullptr);
        vkCmdPushConstants(cmd, cloudPipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cmd, kSkyW / 64, rows, 1);
    };
    const bool sunChanged = bakedNight != int(night) || length(sunDir - bakedSun) > 1e-4f;
    if (sunChanged) {
        dispatchRows(skyCur, 0, kSkyH, time);
        skyPrev = skyCur;
        bakeRow = 0;
        bakeTime = time;
        bakedSun = sunDir;
        bakedNight = int(night);
        skyBlend = 1.0f;
    } else {
        const uint32_t rows = std::min(kSkyRowsPerFrame, kSkyH - bakeRow);
        dispatchRows(skyBake, bakeRow, rows, bakeTime);
        bakeRow += rows;
        if (bakeRow >= kSkyH) {
            const int old = skyPrev;
            skyPrev = skyCur;
            skyCur = skyBake;
            skyBake = old;
            bakeRow = 0;
            bakeTime = time;
        }
        skyBlend = float(bakeRow) / float(kSkyH);
    }
    // Lo horneado tiene que estar escrito antes de que lo lea el raytracer.
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0,
                         nullptr, 0, nullptr);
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
    // material: 0 liso, 1 textura procedural, 2 mosaico, 3 materiales del .mtl (mallas).
    auto add = [&](const float m[3][4], const float prev[3][4], uint32_t kind, const Vec3& albedo, float refl,
                   uint32_t seed, float boundRadius, uint32_t material, const MeshGPU* mesh,
                   bool glassPart = false, bool glassMask = false) {
        if (instances.size() >= kMaxObjects) return;
        const AccelStruct* blas = mesh ? (glassPart ? &mesh->glassBlas : &mesh->blas) : (kind == 2 ? &boxBlas : &sphereBlas);
        if (!blas->handle) return;
        uint32_t i = uint32_t(instances.size());
        VkAccelerationStructureInstanceKHR inst{};
        std::memcpy(&inst.transform, m, sizeof(float) * 12);
        inst.instanceCustomIndex = i;
        // Las bombillas (0x02) y el cristal (0x04) no hacen sombra: los rayos de sombra y de
        // oclusión sólo miran 0x01 (ver el shader).
        inst.mask = (glassPart || glassMask) ? 0x04 : (kind == 3 ? 0x02 : 0x01);
        inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        inst.accelerationStructureReference = blas->address;
        instances.push_back(inst);
        ObjGPU& o = objs[i];
        put(o.albedoRefl, albedo, refl);
        o.info[0] = kind;
        o.info[1] = seed;
        o.info[2] = material;
        o.info[3] = mesh ? (glassPart ? mesh->firstGlassTriangle : mesh->firstTriangle) : 0;
        std::memcpy(o.prev, prev, sizeof(float) * 12);
        const Vec3 center = mesh ? (mesh->bmin + mesh->bmax) * 0.5f : Vec3(0, 0, 0);
        o.extra[0] = boundRadius;
        o.extra[1] = center.x;
        o.extra[2] = center.y;
        o.extra[3] = center.z;
    };
    float m[3][4], pm[3][4];
    const MeshGPU* teapot = teapotMesh >= 0 ? &meshes[size_t(teapotMesh)] : nullptr;
    lights.clear();
    // En el centro, el coche (o, si no hay, la tetera), girando sobre sí mismo, sobre la
    // plataforma del escenario (cuya cara de arriba está a la altura top).
    auto addCenter = [&](float top) {
        if (centerMesh >= 0) {
            const MeshGPU& cm = meshes[size_t(centerMesh)];
            MeshInstance mi = centerPose(cm.bmin, cm.bmax, in.scene.ocean.time, top);
            meshTransform(mi, m);
            meshTransform(centerPose(cm.bmin, cm.bmax, in.prevScene.ocean.time, top), pm);
            add(m, pm, 1, Vec3(1, 1, 1), 0.25f, 0, mi.boundRadius, 3, &cm);
            add(m, pm, 1, Vec3(1, 1, 1), 0.25f, 0, mi.boundRadius, 3, &cm, true); // sus cristales
        } else if (in.scene.meshInst.mesh && teapot) {
            MeshInstance mi = in.scene.meshInst, pmi = in.prevScene.meshInst.mesh ? in.prevScene.meshInst : mi;
            mi.pos = Vec3(0, top, 0);
            pmi.pos = mi.pos;
            meshTransform(mi, m);
            meshTransform(pmi, pm);
            add(m, pm, 1, mi.albedo, mi.reflectivity, 0, mi.boundRadius, 0, teapot); // porcelana lisa
        }
    };
    if (in.platform && in.scenario == 1) {
        const float t = in.scene.ocean.time, pt = in.prevScene.ocean.time;
        // Plataforma blanca brillante, hundida un poco en el prado.
        boxTransform(Vec3(0, 0.5f * (kValleyTop + kValleyBottom), 0),
                     Vec3(kValleyHalf, 0.5f * (kValleyTop - kValleyBottom), kValleyHalf), m);
        add(m, m, 2, Vec3(0.92f, 0.93f, 0.95f), 0.12f, 0, 1e6f, 0, nullptr);
        // Cuatro cristales de cuarzo en las esquinas. material 4 = cristal sólido (refracta,
        // ver el shader), con la máscara 0x04 del cristal: no hace sombra.
        const MeshGPU* crystal = crystalMesh >= 0 ? &meshes[size_t(crystalMesh)] : nullptr;
        for (int i = 0; crystal && i < 4; ++i) {
            const float sx = (i & 1) ? 1.0f : -1.0f, sz = (i & 2) ? 1.0f : -1.0f;
            rotatedBox(Vec3(sx * 5.1f, kValleyTop + 1.4f, sz * 5.1f), Vec3(0.38f, 1.4f, 0.38f), 0.3f * float(i), 0.0f, m);
            add(m, m, 1, Vec3(1, 1, 1), 0, 0xA0u + uint32_t(i), 1.5f, 4, crystal, false, true);
        }
        // Racimos de cristales en las laderas: 3 por racimo, inclinados en distintas direcciones.
        for (int c = 0; c < 12; ++c) {
            const uint32_t k = 0x5000u + uint32_t(c) * 16u;
            const float r = 18.0f + hash01(k) * 26.0f, a = hash01(k + 1) * 6.2831853f;
            const float cx = std::cos(a) * r, cz = std::sin(a) * r;
            for (int j = 0; j < 3; ++j) {
                const uint32_t kj = k + 2 + uint32_t(j) * 4;
                const float ox = (hash01(kj) - 0.5f) * 1.6f, oz = (hash01(kj + 1) - 0.5f) * 1.6f;
                const float hy = 0.9f + hash01(kj + 2) * 1.6f, w = 0.3f + 0.25f * hash01(kj + 3);
                const float ground = valleyHeight(cx + ox, cz + oz);
                rotatedBox(Vec3(cx + ox, ground + hy * 0.75f, cz + oz), Vec3(w, hy, w), hash01(kj + 5) * 6.28f,
                           (hash01(kj + 6) - 0.5f) * 0.9f, m);
                if (crystal) add(m, m, 1, Vec3(1, 1, 1), 0, kj, hy * 1.2f, 4, crystal, false, true);
            }
        }
        // Burbujas de jabón de todos los tamaños flotando a todas las alturas (más abajo que
        // arriba, y más pequeñas que grandes), que suben y bajan despacio.
        for (int b = 0; b < 55; ++b) {
            const uint32_t k = 0x9000u + uint32_t(b) * 8u;
            const float sz = hash01(k + 2), hgt = hash01(k + 4);
            const float r = 6.5f + hash01(k) * 30.0f, a = hash01(k + 1) * 6.2831853f, rad = 0.15f + 1.05f * sz * sz;
            const float x = std::cos(a) * r, z = std::sin(a) * r, ph = hash01(k + 3) * 6.2831853f;
            const float y0 = valleyHeight(x, z) + rad + 0.25f + 11.0f * hgt * hgt;
            Sphere sb{Vec3(x, y0 + 0.35f * std::sin(0.6f * t + ph), z), rad, Vec3(1, 1, 1), 0};
            Sphere sp{Vec3(x, y0 + 0.35f * std::sin(0.6f * pt + ph), z), rad, Vec3(1, 1, 1), 0};
            sphereTransform(sb, m);
            sphereTransform(sp, pm);
            add(m, pm, 0, Vec3(1, 1, 1), 0, k, rad, 4, nullptr, true);
        }
        // "Cristal líquido": gotas macizas de vidrio de colores (material 6), en racimos junto a la
        // plataforma y flotando alrededor. Su color es el de la absorción (Beer-Lambert, como el
        // cuarzo): lo que guarda albedo aquí es σ, cuánto absorbe por canal. La magenta absorbe el
        // verde, la cian el rojo, la naranja el azul... así que son intensas en el centro (donde
        // la luz atraviesa más vidrio) y casi transparentes en el borde.
        {
            const Vec3 absorb[5] = {Vec3(0.15f, 1.9f, 0.35f),   // magenta
                                    Vec3(1.9f, 0.25f, 0.12f),   // cian
                                    Vec3(0.08f, 0.6f, 2.2f),    // naranja
                                    Vec3(2.2f, 1.0f, 0.10f),    // azul
                                    Vec3(0.9f, 1.9f, 0.15f)};   // violeta
            for (int g = 0; g < 46; ++g) {
                const uint32_t k = 0xC000u + uint32_t(g) * 8u;
                // Tres racimos junto a la plataforma (en el suelo) y el resto flotando.
                const int cluster = g % 4;
                float x, z, y, rad = 0.18f + 0.55f * hash01(k + 2) * hash01(k + 2);
                if (cluster < 3) {
                    const float ca = 0.6f + float(cluster) * 2.1f, cr = 8.5f;
                    x = std::cos(ca) * cr + (hash01(k) - 0.5f) * 3.0f;
                    z = std::sin(ca) * cr + (hash01(k + 1) - 0.5f) * 3.0f;
                    y = valleyHeight(x, z) + rad * (0.8f + 2.5f * hash01(k + 3));
                } else {
                    const float r = 7.0f + hash01(k) * 18.0f, a = hash01(k + 1) * 6.2831853f;
                    x = std::cos(a) * r;
                    z = std::sin(a) * r;
                    y = valleyHeight(x, z) + rad + 0.5f + 4.0f * hash01(k + 3);
                }
                const float ph = hash01(k + 4) * 6.2831853f, bob = cluster < 3 ? 0.04f : 0.25f;
                Sphere sg{Vec3(x, y + bob * std::sin(0.8f * t + ph), z), rad, Vec3(1, 1, 1), 0};
                Sphere sp{Vec3(x, y + bob * std::sin(0.8f * pt + ph), z), rad, Vec3(1, 1, 1), 0};
                sphereTransform(sg, m);
                sphereTransform(sp, pm);
                add(m, pm, 0, absorb[hashU(k + 5) % 5u], 0, k, rad, 6, nullptr, true);
            }
        }
        // Orbes de luz: de noche brillan (y alumbran); de día, esferas de cristal esmerilado.
        lights = valleyLights(t);
        std::vector<PointLight> prevLights = valleyLights(pt);
        for (size_t i = 0; i < lights.size(); ++i) {
            Sphere b{lights[i].pos, lights[i].bulbRadius, Vec3(0, 0, 0), 0};
            Sphere pb{prevLights[i].pos, prevLights[i].bulbRadius, Vec3(0, 0, 0), 0};
            sphereTransform(b, m);
            sphereTransform(pb, pm);
            const Vec3& c = lights[i].color;
            const float peak = std::max(c.x, std::max(c.y, c.z));
            if (in.night) add(m, pm, 3, c * (1.1f / peak), 0, 0, lights[i].bulbRadius, 0, nullptr);
            else add(m, pm, 0, c * (0.8f / peak), 0.1f, 0, lights[i].bulbRadius, 0, nullptr);
        }
        if (!in.night) lights.clear();
        // Pasto de verdad alrededor de la cámara: parches de briznas en dos anillos, de 1 m hasta
        // 40 m y de 2 m hasta 90 m. Cada parche sigue la pendiente con un plano (una cizalla: la
        // altura sube con la pendiente y las briznas siguen verticales); el error de ese plano
        // crece con el cuadrado del tamaño del parche, así que los parches son pequeños: con los
        // de 3 y 9 m que había antes se veían escalones y zonas cuadradas. De 60 a 90 m las
        // briznas se acortan hasta fundirse con el suelo, que a esa distancia tiene el color medio
        // del césped: cada brizna ya ocupa menos de un píxel y no se nota el cambio. Más allá,
        // hasta el horizonte, el prado es esa textura.
        if (grassMeshes[0] >= 0) {
            struct Ring { float cell, r0, r1, height; };
            const Ring rings[2] = {{1.0f, 0.0f, 40.0f, 1.0f}, {2.0f, 40.0f, 130.0f, 1.15f}};
            const Vec3 cp = in.camera.pos, cf = in.camera.forward;
            for (int ri = 0; ri < 2; ++ri) {
                const Ring& rg = rings[ri];
                const float S = rg.cell;
                const int cx0 = int(std::floor(cp.x / S)), cz0 = int(std::floor(cp.z / S));
                const int R = int(rg.r1 / S) + 1;
                for (int iz = cz0 - R; iz <= cz0 + R; ++iz)
                    for (int ix = cx0 - R; ix <= cx0 + R; ++ix) {
                        const float px = (float(ix) + 0.5f) * S, pz = (float(iz) + 0.5f) * S;
                        if (std::fabs(px) < kValleyHalf - 0.5f * S && std::fabs(pz) < kValleyHalf - 0.5f * S)
                            continue; // entero bajo la plataforma (lo que asome por el borde queda dentro de la caja)
                        const float dx = px - cp.x, dz = pz - cp.z, d = std::sqrt(dx * dx + dz * dz);
                        // Cada anillo empieza un poco antes de donde acaba el anterior: si no, quedaban
                        // arcos sin pasto en el borde (un parche grande con el centro justo antes de r0
                        // se descartaba, y los pequeños del anillo interior no llegaban hasta él).
                        if (d + 0.75f * S < rg.r0 || d >= rg.r1) continue;
                        // Los que quedan detrás de la cámara (lejos) no aportan a la imagen.
                        if (d > 6.0f + 2.0f * S && (dx * cf.x + dz * cf.z) < -0.3f * d) continue;
                        const float h = valleyHeight(px, pz), e = 0.25f * S;
                        const float gx = (valleyHeight(px + e, pz) - valleyHeight(px - e, pz)) / (2.0f * e);
                        const float gz = (valleyHeight(px, pz + e) - valleyHeight(px, pz - e)) / (2.0f * e);
                        const uint32_t seed = hashU(uint32_t(ix) * 73856093u ^ uint32_t(iz) * 19349663u ^ uint32_t(ri) * 83492791u);
                        // Giro de 0, 90, 180 o 270° y a veces en espejo: el parche cuadrado sigue
                        // cubriendo su celda entera (con un giro cualquiera quedaban calvas en las
                        // esquinas) y aun así hay 8 variantes para que no se note la repetición.
                        const float yaw = float(seed & 3u) * 1.5707963f, mirror = (seed & 4u) ? -1.0f : 1.0f;
                        const float c = std::cos(yaw) * S, sn = std::sin(yaw) * S;
                        float k = rg.height;
                        if (ri == 1) k *= std::clamp((rg.r1 - d) / 40.0f, 0.0f, 1.0f); // se desvanece al final
                        if (k <= 0.02f) continue;
                        const MeshGPU& gm = meshes[size_t(grassMeshes[(seed >> 3) % 3u])];
                        float gmat[3][4] = {{c * mirror, 0, sn, px},
                                            {(gx * c - gz * sn) * mirror, k, gx * sn + gz * c, h - 0.01f * S},
                                            {-sn * mirror, 0, c, pz}};
                        add(gmat, gmat, 1, Vec3(1, 1, 1), 0.0f, seed, 0.75f * S, 5, &gm);
                    }
            }
        }
        addCenter(kValleyTop);
    } else if (in.platform) {
        // Plataforma de mosaico (estática).
        const Vec3 half(kPlatformHalf, 0.5f * (kPlatformTop - kPlatformBottom), kPlatformHalf);
        const Vec3 center(0, 0.5f * (kPlatformTop + kPlatformBottom), 0);
        boxTransform(center, half, m);
        add(m, m, 2, Vec3(0.5f, 0.5f, 0.5f), 0.2f, 0, 1e6f, 2, nullptr);
        // Pérgolas y caseta.
        for (const PlatformBox& b : platformStructures()) {
            boxTransform(b.center, b.half, m);
            add(m, m, 2, b.albedo, b.refl, 0, 1e6f, 0, nullptr);
        }
        // Farolas (poste metálico + bombilla) y farolillos (sólo bombilla).
        lights = platformLights(in.scene.ocean.time, in.scene.ocean, in.lanterns);
        std::vector<PointLight> prevLights = platformLights(in.prevScene.ocean.time, in.prevScene.ocean, in.lanterns);
        for (size_t i = 0; i < lights.size(); ++i) {
            const PointLight &L = lights[i], &P = prevLights[i];
            if (i < 4) {
                float h = 0.5f * (L.pos.y - L.bulbRadius - kPlatformTop);
                boxTransform(Vec3(L.pos.x, kPlatformTop + h, L.pos.z), Vec3(0.05f, h, 0.05f), m);
                add(m, m, 2, Vec3(0.06f, 0.06f, 0.07f), 0.45f, 0, 1e6f, 0, nullptr);
            }
            Sphere b{L.pos, L.bulbRadius, Vec3(0, 0, 0), 0}, pb{P.pos, P.bulbRadius, Vec3(0, 0, 0), 0};
            sphereTransform(b, m);
            sphereTransform(pb, pm);
            // De noche la bombilla se ve con el color de su luz. Si su brillo fuera el de lo que
            // emite, el tonemap la dejaría blanca; con un pico de ~1.1 (x1.6 de exposición de
            // noche) la curva fílmica aún conserva el color. De día
            // están apagadas: una esfera mate de cristal esmerilado, que recibe luz como las demás.
            float peak = std::max(L.color.x, std::max(L.color.y, L.color.z));
            if (in.night || L.indoor) add(m, pm, 3, L.color * (1.1f / peak), 0, 0, L.bulbRadius, 0, nullptr);
            else add(m, pm, 0, L.color * (0.75f / peak), 0.06f, 0, L.bulbRadius, 0, nullptr); // papel de su color
        }
        // De día, farolas y farolillos apagados; las lámparas de interior siguen encendidas.
        if (!in.night) lights.erase(std::remove_if(lights.begin(), lights.end(), [](const PointLight& l) { return !l.indoor; }),
                                    lights.end());
        addCenter(kPlatformTop);
    } else {
        // Plaza: esferas animadas...
        const auto& sph = in.scene.spheres;
        for (size_t i = 0; i < sph.size(); ++i) {
            sphereTransform(sph[i], m);
            sphereTransform(i < in.prevScene.spheres.size() ? in.prevScene.spheres[i] : sph[i], pm);
            // Misma semilla de textura que plazaTexSeed() en la CPU.
            add(m, pm, 0, sph[i].albedo, sph[i].reflectivity, tex::mix(uint32_t(i) * 0x9e3779b9u + 0x1234567u),
                sph[i].radius, 1, nullptr);
        }
        // ... y la tetera del centro.
        if (in.scene.meshInst.mesh && teapot) {
            const MeshInstance& mi = in.scene.meshInst;
            meshTransform(mi, m);
            meshTransform(in.prevScene.meshInst.mesh ? in.prevScene.meshInst : mi, pm);
            add(m, pm, 1, mi.albedo, mi.reflectivity, 0, mi.boundRadius, 0, teapot); // porcelana lisa
        }
    }
    // Mundo infinito: todos los objetos a menos de la distancia de visión.
    auto c0 = std::chrono::steady_clock::now();
    if (in.scenario == 0) collectGridObjects(in.camera.pos, in.viewDist, in.scene.ocean, gridNow);
    else gridNow.clear(); // el valle no tiene el mundo infinito de esferas y teteras
    for (const GridObject& g : gridNow) {
        GridObject prev;
        if (!gridObjectAt(g.ix, g.iz, in.prevScene.ocean, prev) || prev.teapot != g.teapot) prev = g;
        if (g.teapot) {
            if (!teapot) continue;
            meshTransform(g.inst, m);
            meshTransform(prev.inst, pm);
        } else {
            Sphere a{g.center, g.radius, g.albedo, g.reflectivity}, b{prev.center, prev.radius, g.albedo, 0};
            sphereTransform(a, m);
            sphereTransform(b, pm);
        }
        add(m, pm, g.teapot ? 1 : 0, g.albedo, g.reflectivity, g.texSeed, g.radius, 1, g.teapot ? teapot : nullptr);
    }
    lastInstances = instances.size();
    cpuInstancesMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - c0).count();

    // 2) Parámetros del fotograma.
    FrameUBO u{};
    const Camera &c = in.camera, &p = in.prevCamera;
    put(u.camPos, c.pos, c.tanHalfFovY);
    put(u.camFwd, c.forward, c.aspect);
    put(u.camRight, c.right, float(in.scenario)); // w = escenario
    put(u.camUp, c.up, in.gi ? 1.0f : 0.0f); // w = iluminación global
    put(u.prevPos, p.pos, p.tanHalfFovY);
    put(u.prevFwd, p.forward, p.aspect);
    put(u.prevRight, p.right, 0);
    put(u.prevUp, p.up, 0);
    // De noche la luz direccional es la luna: más débil, azulada y desde otro sitio.
    const Vec3 moonDir = normalize(Vec3(-0.8f, 0.35f, 0.3f));
    // El sol a ~59° de altura, desde el sureste: la sombra de cada techo cae casi entera debajo
    // de él (como a mediodía), y el interior de la caseta, abierta al norte, queda a la sombra.
    const Vec3 sunDir = normalize(Vec3(0.45f, 1.2f, 0.55f));
    put(u.sunTime, in.night ? moonDir : sunDir, in.scene.ocean.time);
    {
        const Vec3 skySun = in.night ? moonDir : sunDir;
        const Vec3 skyLight = in.night ? Vec3(0.10f, 0.12f, 0.20f) * 0.8f : Vec3(1.0f, 0.93f, 0.82f) * 2.0f;
        bakeSky(cmd, skySun, skyLight, in.night, in.scene.ocean.time);
        u.skyInfo[0] = skyBlend;
        // Las dos texturas de cielo que funde el raytracer (cambian al terminar cada horneado).
        VkDescriptorImageInfo ii[2] = {{skySampler, skyImg[skyCur].view, VK_IMAGE_LAYOUT_GENERAL},
                                       {skySampler, skyImg[skyPrev].view, VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet w[2]{};
        for (int k = 0; k < 2; ++k) {
            w[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[k].dstSet = s.set;
            w[k].dstBinding = uint32_t(17 + k);
            w[k].descriptorCount = 1;
            w[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w[k].pImageInfo = &ii[k];
        }
        vkUpdateDescriptorSets(vk->device, 2, w, 0, nullptr);
    }
    // Sol algo cálido (la luz directa del sol es más amarilla que la del cielo, que es azul) y
    // luna tenue y fría.
    put(u.sunColor, in.night ? Vec3(0.10f, 0.12f, 0.20f) : Vec3(1.0f, 0.93f, 0.82f) * 2.0f, in.night ? 1.0f : 0.0f);
    u.lightInfo[0] = int32_t(std::min<size_t>(lights.size(), kMaxLights));
    auto* lg = static_cast<LightGPU*>(s.lights.mapped);
    for (int i = 0; i < u.lightInfo[0]; ++i) {
        put(lg[i].pos, lights[i].pos, lights[i].bulbRadius);
        put(lg[i].color, lights[i].color, lights[i].range);
    }
    // Rejilla de luces: primero cuántas por celda, luego dónde empieza cada lista y por
    // último las listas. Formato: (inicio, cantidad) de cada celda y después los índices.
    {
        auto* grid = static_cast<uint32_t*>(s.lightGrid.mapped);
        const size_t header = size_t(kGridN) * kGridN * 2;
        std::vector<uint32_t> count(size_t(kGridN) * kGridN, 0);
        auto forCells = [&](const PointLight& L, auto&& fn) {
            const int x0 = std::max(0, int(std::floor((L.pos.x - L.range - kGridOrigin) / kGridCell)));
            const int x1 = std::min(kGridN - 1, int(std::floor((L.pos.x + L.range - kGridOrigin) / kGridCell)));
            const int z0 = std::max(0, int(std::floor((L.pos.z - L.range - kGridOrigin) / kGridCell)));
            const int z1 = std::min(kGridN - 1, int(std::floor((L.pos.z + L.range - kGridOrigin) / kGridCell)));
            for (int cz = z0; cz <= z1; ++cz)
                for (int cx = x0; cx <= x1; ++cx) {
                    // ¿El círculo del alcance toca la celda? (punto de la celda más cercano a la luz)
                    const float minX = kGridOrigin + float(cx) * kGridCell, minZ = kGridOrigin + float(cz) * kGridCell;
                    const float dx = std::max({minX - L.pos.x, 0.0f, L.pos.x - (minX + kGridCell)});
                    const float dz = std::max({minZ - L.pos.z, 0.0f, L.pos.z - (minZ + kGridCell)});
                    if (dx * dx + dz * dz <= L.range * L.range) fn(size_t(cz) * kGridN + size_t(cx));
                }
        };
        for (int i = 0; i < u.lightInfo[0]; ++i) forCells(lights[size_t(i)], [&](size_t c) { ++count[c]; });
        uint32_t next = uint32_t(header);
        for (size_t c = 0; c < count.size(); ++c) {
            const uint32_t n = std::min<uint32_t>(count[c], uint32_t(header + kGridMaxEntries) - next);
            grid[2 * c] = next;
            grid[2 * c + 1] = 0;
            count[c] = n; // capacidad de la celda
            next += n;
        }
        for (int i = 0; i < u.lightInfo[0]; ++i)
            forCells(lights[size_t(i)], [&](size_t c) {
                if (grid[2 * c + 1] < count[c]) grid[grid[2 * c] + grid[2 * c + 1]++] = uint32_t(i);
            });
    }
    u.p0[0] = in.jitterX;
    u.p0[1] = in.jitterY;
    u.p0[2] = 2.0f * c.tanHalfFovY / float(renderH) * in.footprint; // ángulo del ray cone por píxel
    // Distancia de la bruma: en el valle, lejos, para que el prado llegue hasta el horizonte.
    u.p0[3] = in.scenario == 1 ? 260.0f : in.viewDist;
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
    std::memcpy(s.ubo.mapped, &u, sizeof u);

    // 3) Construir el TLAS y esperar a que termine antes de trazar.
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
        vk->destroyBuffer(s.lights);
        vk->destroyBuffer(s.lightGrid);
    }
    destroyImages();
    destroyAccel(*vk, sphereBlas);
    destroyAccel(*vk, boxBlas);
    vk->destroyBuffer(boxVertices);
    vk->destroyBuffer(boxIndices);
    for (MeshGPU& g : meshes) {
        destroyAccel(*vk, g.blas);
        destroyAccel(*vk, g.glassBlas);
        vk->destroyBuffer(g.vertices);
        vk->destroyBuffer(g.indices);
        vk->destroyBuffer(g.glassIndices);
    }
    meshes.clear();
    for (Buffer* b : {&cornerNormalBuf, &cornerUVBuf, &triInfoBuf, &materialBuf, &cornerTangentBuf})
        vk->destroyBuffer(*b);
    for (Image& img : skyImg) vk->destroyImage(img);
    vkDestroySampler(vk->device, skySampler, nullptr);
    vkDestroyPipeline(vk->device, cloudPipe, nullptr);
    vkDestroyPipelineLayout(vk->device, cloudPipeLayout, nullptr);
    vkDestroyDescriptorPool(vk->device, cloudPool, nullptr);
    vkDestroyDescriptorSetLayout(vk->device, cloudSetLayout, nullptr);
    destroyTextureArray(colorTex);
    destroyTextureArray(normalTex);
    vkDestroySampler(vk->device, sampler, nullptr);
    vkDestroyQueryPool(vk->device, queries, nullptr);
    vkDestroyPipeline(vk->device, pipeline, nullptr);
    vkDestroyPipelineLayout(vk->device, pipeLayout, nullptr);
    vkDestroyDescriptorPool(vk->device, pool, nullptr);
    vkDestroyDescriptorSetLayout(vk->device, setLayout, nullptr);
    vk = nullptr;
}
