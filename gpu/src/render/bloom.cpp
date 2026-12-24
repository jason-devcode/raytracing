#include "bloom.h"

#include <cmath>

#include <algorithm>

bool BloomPass::init(VkContext& ctx, std::string& error) {
    vk = &ctx;
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK_CHECK(vkCreateSampler(vk->device, &sci, nullptr, &samp));
    VkDescriptorSetLayoutBinding b[3];
    for (uint32_t i = 0; i < 3; ++i)
        b[i] = {i, i == 0 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 3;
    lci.pBindings = b;
    VK_CHECK(vkCreateDescriptorSetLayout(vk->device, &lci, nullptr, &setLayout));
    const uint32_t sets = 2 * kLevels + 2 * VkContext::kFramesInFlight;
    const VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, sets},
                                        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * sets}};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = sets;
    pci.poolSizeCount = 2;
    pci.pPoolSizes = ps;
    VK_CHECK(vkCreateDescriptorPool(vk->device, &pci, nullptr, &pool));
    auto allocate = [&](VkDescriptorSet& s) {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &setLayout;
        VK_CHECK(vkAllocateDescriptorSets(vk->device, &ai, &s));
    };
    for (VkDescriptorSet& s : downSet) allocate(s);
    for (VkDescriptorSet& s : upSet) allocate(s);
    for (VkDescriptorSet& s : brightSet) allocate(s);
    for (VkDescriptorSet& s : finalSet) allocate(s);
    return pipe.create(vk->device, "bloom", setLayout, 40, error);
}

void BloomPass::write(VkDescriptorSet set, const Image& dst, const Image& a, const Image& b) {
    const VkDescriptorImageInfo ii[3] = {{VK_NULL_HANDLE, dst.view, VK_IMAGE_LAYOUT_GENERAL},
                                         {samp, a.view, VK_IMAGE_LAYOUT_GENERAL},
                                         {samp, b.view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w[3]{};
    for (uint32_t i = 0; i < 3; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[i].pImageInfo = &ii[i];
    }
    vkUpdateDescriptorSets(vk->device, 3, w, 0, nullptr);
}

void BloomPass::resize(uint32_t w, uint32_t h) {
    vkDeviceWaitIdle(vk->device);
    VkCommandBuffer cmd = vk->beginOneShot();
    auto make = [&](Image& im, uint32_t iw, uint32_t ih) {
        vk->destroyImage(im);
        im = vk->createImage(std::max(iw, 1u), std::max(ih, 1u), VK_FORMAT_R16G16B16A16_SFLOAT,
                             VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        VkContext::imageBarrier(cmd, im.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    };
    make(out, w, h);
    for (int i = 0; i < kLevels; ++i) make(level[i], w >> (i + 1), h >> (i + 1));
    vk->endOneShot(cmd);
    for (int i = 1; i < kLevels; ++i) write(downSet[i], level[i], level[i - 1], level[i - 1]);
    for (int i = 0; i + 1 < kLevels; ++i) write(upSet[i], level[i], level[i + 1], level[i + 1]);
}

const Image& BloomPass::record(VkCommandBuffer cmd, int slot, const Image& scene, bool interior, const Look& look, int frame) {
    if (out.width != scene.width || out.height != scene.height) resize(scene.width, scene.height);
    write(brightSet[slot], level[0], scene, scene); // los de este hueco ya no los usa la GPU
    write(finalSet[slot], out, scene, level[0]);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.pipeline);
    auto pass = [&](VkDescriptorSet set, int mode, const Image& dst) {
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0,
                             nullptr, 0, nullptr);
        const struct {
            int32_t mode;
            float interior, blender, exposure, contrast, saturation, warmth, glow, vignette, grain;
        } pc{mode, interior ? look.inRoom : 0.0f, look.curve == 4 ? -2.0f : look.curve == 3 ? -1.0f : look.curve ? float(look.curve == 2) : interior ? look.inRoom : 0.0f, std::exp2(look.exposure), look.contrast,
             look.saturation, look.warmth, look.glow, look.vignette, look.grain > 0 ? float(frame % 64) + std::min(0.045f * look.grain, 0.9f) : 0.0f};
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.layout, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cmd, pipe.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cmd, (dst.width + 7) / 8, (dst.height + 7) / 8, 1);
    };
    pass(brightSet[slot], 0, level[0]);
    for (int i = 1; i < kLevels; ++i) pass(downSet[i], 1, level[i]);
    for (int i = kLevels - 2; i >= 0; --i) pass(upSet[i], 2, level[i]);
    pass(finalSet[slot], 3, out);
    return out;
}

void BloomPass::destroy() {
    if (!vk) return;
    vkDeviceWaitIdle(vk->device);
    for (Image& im : level) vk->destroyImage(im);
    vk->destroyImage(out);
    vkDestroySampler(vk->device, samp, nullptr);
    pipe.destroy(vk->device);
    vkDestroyDescriptorPool(vk->device, pool, nullptr);
    vkDestroyDescriptorSetLayout(vk->device, setLayout, nullptr);
    vk = nullptr;
}
