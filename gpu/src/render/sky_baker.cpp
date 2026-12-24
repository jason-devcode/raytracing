#include "sky_baker.h"

#include <algorithm>

bool SkyBaker::init(VkContext& ctx, std::string& error) {
    vk = &ctx;
    // Tres texturas RGBA16F: luz dispersada por las nubes (rgb) y transmitancia (a).
    VkCommandBuffer cmd = vk->beginOneShot();
    for (Image& im : img) {
        im = vk->createImage(kW, kH, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        VkContext::imageBarrier(cmd, im.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    }
    for (Image& im : dist) {
        im = vk->createImage(kW / 64, kH / 64, VK_FORMAT_R32_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        VkContext::imageBarrier(cmd, im.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    }
    vk->endOneShot(cmd);
    // Muestreo bilineal; el borde de la textura es el horizonte.
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK_CHECK(vkCreateSampler(vk->device, &sci, nullptr, &samp));
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    VK_CHECK(vkCreateSampler(vk->device, &sci, nullptr, &noiseSamp));
    noise = vk->createImage(kNoiseSize, kNoiseSize, VK_FORMAT_R16G16B16A16_SFLOAT,
                            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, kNoiseSize);
    map = vk->createImage(kMapSize, kMapSize, VK_FORMAT_R16G16B16A16_SFLOAT,
                          VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    sea = vk->createImage(256, 32, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    // Descriptores del horneado: la imagen de salida, el ruido y el mapa.
    VkDescriptorSetLayoutBinding b[4] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}}; // distancia de la nube
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 4;
    lci.pBindings = b;
    VK_CHECK(vkCreateDescriptorSetLayout(vk->device, &lci, nullptr, &setLayout));
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 28}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 28}};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = 14;
    pci.poolSizeCount = 2;
    pci.pPoolSizes = ps;
    VK_CHECK(vkCreateDescriptorPool(vk->device, &pci, nullptr, &pool));
    VkDescriptorSetLayout layouts[5] = {setLayout, setLayout, setLayout, setLayout, setLayout};
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool;
    ai.descriptorSetCount = 5;
    ai.pSetLayouts = layouts;
    VK_CHECK(vkAllocateDescriptorSets(vk->device, &ai, sets));
    for (int i = 0; i < 5; ++i) {
        const VkDescriptorImageInfo out{VK_NULL_HANDLE, i < 3 ? img[i].view : i == 3 ? noise.view : map.view, VK_IMAGE_LAYOUT_GENERAL};
        const VkDescriptorImageInfo in{noiseSamp, noise.view, VK_IMAGE_LAYOUT_GENERAL};
        const VkDescriptorImageInfo mapIn{samp, map.view, VK_IMAGE_LAYOUT_GENERAL};
        const VkDescriptorImageInfo distOut{VK_NULL_HANDLE, dist[i < 3 ? i : 0].view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w[4]{};
        for (uint32_t k = 0; k < 4; ++k) {
            w[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[k].dstSet = sets[i];
            w[k].dstBinding = k;
            w[k].descriptorCount = 1;
            w[k].descriptorType = b[k].descriptorType;
            w[k].pImageInfo = k == 0 ? &out : k == 1 ? &in : k == 2 ? &mapIn : &distOut;
        }
        vkUpdateDescriptorSets(vk->device, 4, w, 0, nullptr);
    }
    // El reflejo del mar: la tira de salida y las dos texturas del cielo, en cada combinación.
    for (int c = 0; c < 3; ++c)
        for (int p = 0; p < 3; ++p) {
            ai.descriptorSetCount = 1;
            VK_CHECK(vkAllocateDescriptorSets(vk->device, &ai, &seaSets[c][p]));
            const VkDescriptorImageInfo info[3] = {{VK_NULL_HANDLE, sea.view, VK_IMAGE_LAYOUT_GENERAL},
                                                   {samp, img[c].view, VK_IMAGE_LAYOUT_GENERAL},
                                                   {samp, img[p].view, VK_IMAGE_LAYOUT_GENERAL}};
            VkWriteDescriptorSet w[3]{};
            for (uint32_t k = 0; k < 3; ++k) {
                w[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                w[k].dstSet = seaSets[c][p];
                w[k].dstBinding = k;
                w[k].descriptorCount = 1;
                w[k].descriptorType = b[k].descriptorType;
                w[k].pImageInfo = &info[k];
            }
            vkUpdateDescriptorSets(vk->device, 3, w, 0, nullptr);
        }
    if (!seaPipe.create(vk->device, "sea_sky", setLayout, 48, error)) return false;
    if (!pipe.create(vk->device, "clouds", setLayout, 96, error)) return false;

    if (!mapPipe.create(vk->device, "cloud_map", setLayout, 48, error)) return false;

    // El ruido, una sola vez.
    ComputePipeline noisePipe;
    if (!noisePipe.create(vk->device, "cloud_noise", setLayout, 0, error)) return false;
    cmd = vk->beginOneShot();
    VkContext::imageBarrier(cmd, noise.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_ACCESS_SHADER_WRITE_BIT);
    VkContext::imageBarrier(cmd, sea.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_ACCESS_SHADER_WRITE_BIT);
    VkContext::imageBarrier(cmd, map.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_ACCESS_SHADER_WRITE_BIT);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, noisePipe.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, noisePipe.layout, 0, 1, &sets[3], 0, nullptr);
    vkCmdDispatch(cmd, kNoiseSize / 8, kNoiseSize / 8, kNoiseSize / 8);
    VkContext::imageBarrier(cmd, noise.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    vk->endOneShot(cmd);
    noisePipe.destroy(vk->device);
    return true;
}

void SkyBaker::averageForSea(VkCommandBuffer cmd) {
    const float pc[12] = {blendNow, currentAge(), previousAge()};
    auto barrier = [&](VkAccessFlags from, VkAccessFlags to) {
        VkContext::imageBarrier(cmd, sea.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, from, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, to);
    };
    barrier(VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, seaPipe.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, seaPipe.layout, 0, 1, &seaSets[cur][prev], 0, nullptr);
    vkCmdPushConstants(cmd, seaPipe.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(cmd, sea.width / 8, sea.height / 8, 1);
    barrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
}

void SkyBaker::makeMap(VkCommandBuffer cmd, float time) {
    const float pc[12] = {clear, 0, 0, 0, 0, 0, 0, time};
    auto barrier = [&](VkAccessFlags from, VkAccessFlags to) {
        VkContext::imageBarrier(cmd, map.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, from, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, to);
    };
    barrier(VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT); // que nadie lea ya el anterior
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mapPipe.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mapPipe.layout, 0, 1, &sets[4], 0, nullptr);
    vkCmdPushConstants(cmd, mapPipe.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(cmd, kMapSize / 8, kMapSize / 8, 1);
    barrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
}

void SkyBaker::dispatchRows(VkCommandBuffer cmd, int target, uint32_t row0, uint32_t rows, uint32_t block) {
    struct Push {
        float sunDir[4], sunColor[4];
        int32_t rows[4];
        float sky[4], horizon[4], ground[4];
    };
    const Light& l = baked[target];
    const Push pc{{l.dir.x, l.dir.y, l.dir.z, l.phase},
                  {l.color.x, l.color.y, l.color.z, bakedAt[target]},
                  {int32_t(row0), int32_t(rows), int32_t(kW), int32_t(block)},
                  {l.sky.x, l.sky.y, l.sky.z, l.clock ? 1.0f : 0.0f},
                  {l.horizon.x, l.horizon.y, l.horizon.z, 0},
                  {l.ground.x, l.ground.y, l.ground.z, 0}};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.layout, 0, 1, &sets[target], 0, nullptr);
    vkCmdPushConstants(cmd, pipe.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cmd, (kW / block + 63) / 64, rows, 1);
}

// Cuánto ha cambiado, por canal, la luz que reciben las nubes desde que se horneó la textura i.
Vec3 SkyBaker::tint(int i) const {
    const Light &a = baked[i], &b = live;
    if (!a.clock || !b.clock) return {1, 1, 1};
    const auto sum = [](const Light& l) { return l.color * 0.42f + l.sky * 0.45f + l.horizon * 0.6f + Vec3(1e-4f, 1e-4f, 1e-4f); };
    const Vec3 x = sum(a), y = sum(b);
    const auto k = [](float n, float d) { return std::clamp(n / d, 0.02f, 8.0f); };
    return {k(y.x, x.x), k(y.y, x.y), k(y.z, x.z)};
}

void SkyBaker::update(VkCommandBuffer cmd, const Vec3& sunDir, const Vec3& sunColor, float phase, float time) {
    Light l;
    l.dir = sunDir;
    l.color = sunColor;
    l.phase = phase;
    update(cmd, l, !any || live.clock || live.phase != phase || length(sunDir - live.dir) > 1e-4f, time);
}

void SkyBaker::update(VkCommandBuffer cmd, const Light& l, bool jump, float time) {
    follow = l.clock && length(l.dir - baked[cur].dir) + length(l.color - baked[cur].color) * 0.3f + length(l.sky - baked[cur].sky) > 0.012f;
    // Sin atracones tras un parón: como mucho 4 filas por fotograma.
    if (follow) rowsDue = std::max(rowsDue, kFollowRows);
    else rowsDue = std::min(rowsDue + std::max(time - now, 0.0f) / kPeriod * float(kH), 4.0f);
    now = time;
    jump = jump || !any || live.clock != l.clock;
    live = l;
    if (jump) {
        // Ha cambiado la luz de golpe: un cielo provisional, ya.
        any = true;
        baked[cur] = l;
        bakedAt[cur] = time;
        prev = cur;
        next = (cur + 1) % 3; // nunca la que se está viendo
        row = 0;
        blendNow = 1.0f;
        draft = true;
        fade = 0;
        makeMap(cmd, time);
        dispatchRows(cmd, cur, 0, kH / kDraftBlock, kDraftBlock);
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb,
                             0, nullptr, 0, nullptr);
        averageForSea(cmd);
        return;
    }
    if (row >= kH) {
        // Completa (la barrera entre fotogramas del renderer ya la dejó lista para leer).
        prev = cur;
        cur = next;
        next = 3 - prev - cur; // la que no se está viendo
        row = 0;
        fade = draft ? kFadeFrames : 0;
        draft = false;
    }
    if (fade > 0) {
        // Del provisional al definitivo, deprisa; luego el provisional ya no pinta nada.
        blendNow = 1.0f - float(--fade) / float(kFadeFrames);
        if (fade == 0) prev = cur;
    } else {
        blendNow = float(row) / float(kH);
    }
    averageForSea(cmd);
}

void SkyBaker::bakeRows(VkCommandBuffer cmd) {
    // Se hornea para dentro de dos periodos: uno en calcularse y otro en aparecer del todo. Así
    // se usa entre un periodo antes y uno después de su instante.
    // (El que sustituye a un provisional se ve enseguida: para dentro de medio.)
    if (draft) rowsDue = std::max(rowsDue, float(kFastRows));
    const uint32_t rows = std::min(uint32_t(rowsDue), kH - row);
    if (!rows) return;
    rowsDue -= float(rows);
    if (row == 0) {
        baked[next] = live;
        bakedAt[next] = now + (follow ? 0.04f : draft ? 0.5f : 2.0f) * kPeriod;
        makeMap(cmd, bakedAt[next]);
    }
    dispatchRows(cmd, next, row, rows);
    row += rows;
}

void SkyBaker::destroy() {
    if (!vk) return;
    for (Image& im : img) vk->destroyImage(im);
    for (Image& im : dist) vk->destroyImage(im);
    vk->destroyImage(noise);
    vk->destroyImage(map);
    vk->destroyImage(sea);
    seaPipe.destroy(vk->device);
    mapPipe.destroy(vk->device);
    vkDestroySampler(vk->device, samp, nullptr);
    vkDestroySampler(vk->device, noiseSamp, nullptr);
    pipe.destroy(vk->device);
    vkDestroyDescriptorPool(vk->device, pool, nullptr);
    vkDestroyDescriptorSetLayout(vk->device, setLayout, nullptr);
    vk = nullptr;
}
