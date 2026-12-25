#include "ground_cache.h"
#include "descriptors.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr float kPixelsPerPoint = 0.80f; // un punto guardado mide algo más que un píxel: si no, la ventana no cubre la pantalla
constexpr uint32_t kEmpty = 0x80008000u;
uint32_t pack(int x, int y) { return (uint32_t(x) & 0xFFFFu) | uint32_t(y) << 16; }
size_t slotOf(int x, int y, int level) { return size_t(level) * GroundCache::kAcross * GroundCache::kAcross + size_t((y & (GroundCache::kAcross - 1)) * GroundCache::kAcross + (x & (GroundCache::kAcross - 1))); }
constexpr size_t kTable = size_t(GroundCache::kLevels) * GroundCache::kAcross * GroundCache::kAcross;
} // namespace

bool GroundCache::init(VkContext& ctx, VkDescriptorSetLayout frameSet, std::string& error) {
    if (vk) return true;
    vk = &ctx;
    const VkDescriptorType types[3] = {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
    VkDescriptorSetLayoutBinding b[3];
    VkDescriptorPoolSize sizes[3];
    for (uint32_t i = 0; i < 3; ++i) {
        b[i] = {i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        sizes[i] = {types[i], VkContext::kFramesInFlight};
    }
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 3;
    lci.pBindings = b;
    VK_CHECK(vkCreateDescriptorSetLayout(vk->device, &lci, nullptr, &setLayout));
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = VkContext::kFramesInFlight;
    pci.poolSizeCount = 3;
    pci.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(vk->device, &pci, nullptr, &pool));
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT; // la ventana da la vuelta: al moverse no hay que copiar nada
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK_CHECK(vkCreateSampler(vk->device, &sci, nullptr, &sampler));
    heights = vk->createImage(kSide, kSide, VK_FORMAT_R16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, kLevels);
    VkCommandBuffer cmd = vk->beginOneShot();
    VkContext::imageBarrier(cmd, heights.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    vk->endOneShot(cmd);
    for (Slot& s : slots) {
        s.data = vk->createBuffer(kTable * 4 + size_t(kBudget) * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VkContext::Memory::Shared);
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &setLayout;
        VK_CHECK(vkAllocateDescriptorSets(vk->device, &ai, &s.set));
        DescriptorWriter(vk->device, s.set).target(0, heights.view).storage(1, s.data).texture(2, sampler, heights.view);
    }
    table.assign(kTable, kEmpty);
    return bake.create(vk->device, "ground_bake", frameSet, 0, error, setLayout);
}

void GroundCache::update(VkCommandBuffer cmd, int slotIndex, VkDescriptorSet frame, const Camera& c, float pixel, uint64_t look) {
    if (look != shown) {
        table.assign(kTable, kEmpty);
        shown = look;
    }
    jobs.clear();
    const float h = std::max(c.pos.y, 0.004f), tanY = c.tanHalfFovY, tanX = tanY * c.aspect;
    const Vec3 ahead = length(Vec3(c.forward.x, 0, c.forward.z)) > 1e-3f ? normalize(Vec3(c.forward.x, 0, c.forward.z)) : normalize(Vec3(c.up.x, 0, c.up.z));
    // Entre qué distancias se ve suelo: del borde de abajo de la imagen al de arriba.
    const float down = std::asin(std::clamp(-c.forward.y, -1.0f, 1.0f)), half = std::atan(tanY);
    const float nearest = h / std::sin(std::clamp(down + half, 0.02f, 1.5707f)), farthest = h / std::sin(std::clamp(down - half, 0.015f, 1.5707f));
    for (int k = 0; k < kLevels; ++k) {
        const float texel = kFinest * float(1 << k), tile = texel * kTile;
        // A qué distancia se usa este nivel (la huella de un píxel es pixel · t · raíz(t / h)): ahí se centra su ventana.
        const float t = std::clamp(std::pow(texel * kPixelsPerPoint * std::sqrt(h) / pixel, 2.0f / 3.0f), nearest, farthest), away = std::sqrt(t * t - h * h);
        const int cx = int(std::floor((c.pos.x + ahead.x * away) / tile)), cz = int(std::floor((c.pos.z + ahead.z * away) / tile));
        if (std::abs(cx) > 32000 || std::abs(cz) > 32000) continue; // tan lejos del centro que el número no cabe: se calcula al momento
        const float margin = 0.71f * tile + std::min(0.03f, 4 * tile);
        for (int y = cz - kAcross / 2; y < cz + kAcross / 2; ++y)
            for (int x = cx - kAcross / 2; x < cx + kAcross / 2; ++x) {
                if (table[slotOf(x, y, k)] == pack(x, y)) continue;
                const Vec3 d((float(x) + 0.5f) * tile - c.pos.x, -c.pos.y, (float(y) + 0.5f) * tile - c.pos.z);
                const float z = dot(d, c.forward);
                if (z < -margin || std::fabs(dot(d, c.right)) > std::max(z, 0.0f) * tanX + margin * 1.6f || std::fabs(dot(d, c.up)) > std::max(z, 0.0f) * tanY + margin * 1.6f) continue;
                const float far = length(d), level = std::log2(pixel * far * std::sqrt(far / h) / (kPixelsPerPoint * kFinest)), reach = 1.45f * tile / far;
                if (float(k) < level - 1.1f - reach || float(k) > level + 1.6f + reach) { // un nivel de más por arriba: es el que se usa mientras llega el bueno
                    if (!(k == 0 && level < 0) && !(k == kLevels - 1 && level > float(k))) continue;
                }
                jobs.push_back({x, y, k, -float(k) * 100.0f + std::min(far / h, 90.0f)});
            }
    }
    const size_t n = std::min(jobs.size(), size_t(kBudget));
    std::partial_sort(jobs.begin(), jobs.begin() + ptrdiff_t(n), jobs.end(), [](const Job& a, const Job& b) { return a.order < b.order; });
    baked = int(n);
    int32_t list[kBudget][4] = {};
    for (size_t i = 0; i < n; ++i) {
        list[i][0] = jobs[i].x;
        list[i][1] = jobs[i].y;
        list[i][2] = jobs[i].level;
        table[slotOf(jobs[i].x, jobs[i].y, jobs[i].level)] = pack(jobs[i].x, jobs[i].y);
    }
    Slot& s = slots[slotIndex];
    std::memcpy(s.data.mapped, table.data(), kTable * 4);
    std::memcpy(static_cast<char*>(s.data.mapped) + kTable * 4, list, n * 16);
    if (!n) return;
    const auto wait = [&] {
        VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
    };
    wait(); // el fotograma anterior puede estar leyendo lo que se va a pisar
    const VkDescriptorSet sets[2] = {frame, s.set};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, bake.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, bake.layout, 0, 2, sets, 0, nullptr);
    vkCmdDispatch(cmd, (kTile / 8) * (kTile / 8), uint32_t(n), 1);
    wait();
}

void GroundCache::destroy() {
    if (!vk) return;
    for (Slot& s : slots) vk->destroyBuffer(s.data);
    vk->destroyImage(heights);
    vkDestroySampler(vk->device, sampler, nullptr);
    bake.destroy(vk->device);
    vkDestroyDescriptorPool(vk->device, pool, nullptr);
    vkDestroyDescriptorSetLayout(vk->device, setLayout, nullptr);
    vk = nullptr;
}
