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
    // Muestreo bilineal; en horizontal (el acimut) da la vuelta, en vertical no.
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK_CHECK(vkCreateSampler(vk->device, &sci, nullptr, &samp));
    // Pipeline del horneado: una imagen de salida y parámetros por push constants.
    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 1;
    lci.pBindings = &b;
    VK_CHECK(vkCreateDescriptorSetLayout(vk->device, &lci, nullptr, &setLayout));
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = 3;
    pci.poolSizeCount = 1;
    pci.pPoolSizes = &ps;
    VK_CHECK(vkCreateDescriptorPool(vk->device, &pci, nullptr, &pool));
    VkDescriptorSetLayout layouts[3] = {setLayout, setLayout, setLayout};
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool;
    ai.descriptorSetCount = 3;
    ai.pSetLayouts = layouts;
    VK_CHECK(vkAllocateDescriptorSets(vk->device, &ai, sets));
    for (int i = 0; i < 3; ++i) {
        VkDescriptorImageInfo ii{VK_NULL_HANDLE, img[i].view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = sets[i];
        w.dstBinding = 0;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        w.pImageInfo = &ii;
        vkUpdateDescriptorSets(vk->device, 1, &w, 0, nullptr);
    }
    return pipe.create(vk->device, "clouds", setLayout, 48, error);
}

// Normalmente sólo kRowsPerFrame filas por fotograma de la textura que se está calculando (con
// el viento de cuando empezó): cuando está completa pasa a ser la actual, la actual pasa a ser
// la anterior, y el raytracer funde de una a otra mientras se calcula la siguiente, así que las
// nubes se mueven sin saltos.
void SkyBaker::bake(VkCommandBuffer cmd, const Vec3& sunDir, const Vec3& sunColor, bool night, float time) {
    struct Push {
        float sunDir[4], sunColor[4];
        int32_t rows[4];
    };
    auto dispatchRows = [&](int target, uint32_t row0, uint32_t rows, float t) {
        Push pc{{sunDir.x, sunDir.y, sunDir.z, night ? 1.0f : 0.0f},
                {sunColor.x, sunColor.y, sunColor.z, t},
                {int32_t(row0), int32_t(rows), int32_t(kW), int32_t(kH)}};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.layout, 0, 1, &sets[target], 0, nullptr);
        vkCmdPushConstants(cmd, pipe.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cmd, kW / 64, rows, 1);
    };
    const bool sunChanged = bakedNight != int(night) || length(sunDir - bakedSun) > 1e-4f;
    if (sunChanged) {
        dispatchRows(cur, 0, kH, time);
        prev = cur;
        row = 0;
        bakeTime = time;
        bakedSun = sunDir;
        bakedNight = int(night);
        blendNow = 1.0f;
    } else {
        const uint32_t rows = std::min(kRowsPerFrame, kH - row);
        dispatchRows(next, row, rows, bakeTime);
        row += rows;
        if (row >= kH) {
            const int old = prev;
            prev = cur;
            cur = next;
            next = old;
            row = 0;
            bakeTime = time;
        }
        blendNow = float(row) / float(kH);
    }
    // Lo horneado tiene que estar escrito antes de que lo lea el raytracer.
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0,
                         nullptr, 0, nullptr);
}

void SkyBaker::destroy() {
    if (!vk) return;
    for (Image& im : img) vk->destroyImage(im);
    vkDestroySampler(vk->device, samp, nullptr);
    pipe.destroy(vk->device);
    vkDestroyDescriptorPool(vk->device, pool, nullptr);
    vkDestroyDescriptorSetLayout(vk->device, setLayout, nullptr);
    vk = nullptr;
}
