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
    // Descriptores del horneado: la imagen de salida y el ruido.
    VkDescriptorSetLayoutBinding b[2] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 2;
    lci.pBindings = b;
    VK_CHECK(vkCreateDescriptorSetLayout(vk->device, &lci, nullptr, &setLayout));
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4}};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = 4;
    pci.poolSizeCount = 2;
    pci.pPoolSizes = ps;
    VK_CHECK(vkCreateDescriptorPool(vk->device, &pci, nullptr, &pool));
    VkDescriptorSetLayout layouts[4] = {setLayout, setLayout, setLayout, setLayout};
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool;
    ai.descriptorSetCount = 4;
    ai.pSetLayouts = layouts;
    VK_CHECK(vkAllocateDescriptorSets(vk->device, &ai, sets));
    for (int i = 0; i < 4; ++i) {
        const VkDescriptorImageInfo out{VK_NULL_HANDLE, i < 3 ? img[i].view : noise.view, VK_IMAGE_LAYOUT_GENERAL};
        const VkDescriptorImageInfo in{noiseSamp, noise.view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w[2]{};
        for (uint32_t k = 0; k < 2; ++k) {
            w[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[k].dstSet = sets[i];
            w[k].dstBinding = k;
            w[k].descriptorCount = 1;
            w[k].descriptorType = b[k].descriptorType;
            w[k].pImageInfo = k == 0 ? &out : &in;
        }
        vkUpdateDescriptorSets(vk->device, 2, w, 0, nullptr);
    }
    if (!pipe.create(vk->device, "clouds", setLayout, 48, error)) return false;

    // El ruido, una sola vez.
    ComputePipeline noisePipe;
    if (!noisePipe.create(vk->device, "cloud_noise", setLayout, 0, error)) return false;
    cmd = vk->beginOneShot();
    VkContext::imageBarrier(cmd, noise.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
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

void SkyBaker::dispatchRows(VkCommandBuffer cmd, int target, uint32_t row0, uint32_t rows, uint32_t block) {
    struct Push {
        float sunDir[4], sunColor[4];
        int32_t rows[4];
    };
    const Push pc{{sun.x, sun.y, sun.z, bakedNight ? 1.0f : 0.0f},
                  {light.x, light.y, light.z, bakedAt[target]},
                  {int32_t(row0), int32_t(rows), int32_t(kW), int32_t(block)}};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.layout, 0, 1, &sets[target], 0, nullptr);
    vkCmdPushConstants(cmd, pipe.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cmd, (kW / block + 63) / 64, rows, 1);
}

void SkyBaker::update(VkCommandBuffer cmd, const Vec3& sunDir, const Vec3& sunColor, bool night, float time) {
    // Sin atracones tras un parón: como mucho 4 filas por fotograma.
    rowsDue = std::min(rowsDue + std::max(time - now, 0.0f) / kPeriod * float(kH), 4.0f);
    now = time;
    if (bakedNight != int(night) || length(sunDir - sun) > 1e-4f) {
        // Ha cambiado la luz: un cielo provisional, ya.
        sun = sunDir;
        light = sunColor;
        bakedNight = int(night);
        bakedAt[cur] = time;
        prev = cur;
        next = (cur + 1) % 3; // nunca la que se está viendo
        row = 0;
        blendNow = 1.0f;
        draft = true;
        fade = 0;
        dispatchRows(cmd, cur, 0, kH / kDraftBlock, kDraftBlock);
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb,
                             0, nullptr, 0, nullptr);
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
}

void SkyBaker::bakeRows(VkCommandBuffer cmd) {
    // Se hornea para dentro de dos periodos: uno en calcularse y otro en aparecer del todo. Así
    // se usa entre un periodo antes y uno después de su instante.
    // (El que sustituye a un provisional se ve enseguida: para dentro de medio.)
    if (row == 0) bakedAt[next] = now + (draft ? 0.5f : 2.0f) * kPeriod;
    if (draft) rowsDue = float(kFastRows);
    const uint32_t rows = std::min(uint32_t(rowsDue), kH - row);
    if (!rows) return;
    rowsDue -= float(rows);
    dispatchRows(cmd, next, row, rows);
    row += rows;
}

void SkyBaker::destroy() {
    if (!vk) return;
    for (Image& im : img) vk->destroyImage(im);
    vk->destroyImage(noise);
    vkDestroySampler(vk->device, samp, nullptr);
    vkDestroySampler(vk->device, noiseSamp, nullptr);
    pipe.destroy(vk->device);
    vkDestroyDescriptorPool(vk->device, pool, nullptr);
    vkDestroyDescriptorSetLayout(vk->device, setLayout, nullptr);
    vk = nullptr;
}
