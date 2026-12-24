#include "bloom.h"

#include <algorithm>

bool BloomPass::init(VkContext& ctx, std::string& error) {
    vk = &ctx;
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK_CHECK(vkCreateSampler(vk->device, &sci, nullptr, &samp));
    VkDescriptorSetLayoutBinding b[4];
    for (uint32_t i = 0; i < 4; ++i)
        b[i] = {i, i == 0 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 4;
    lci.pBindings = b;
    VK_CHECK(vkCreateDescriptorSetLayout(vk->device, &lci, nullptr, &setLayout));
    const uint32_t sets = 4 + 2 * kLevels + VkContext::kFramesInFlight;
    const VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, sets},
                                        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 * sets}};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = sets;
    pci.poolSizeCount = 2;
    pci.pPoolSizes = ps;
    VK_CHECK(vkCreateDescriptorPool(vk->device, &pci, nullptr, &pool));
    for (VkDescriptorSet* s : {first, second})
        for (int i = 0; i < 2; ++i) s[i] = makeSet();
    for (int i = 0; i < kLevels; ++i) {
        downSet[i] = makeSet();
        upSet[i] = makeSet();
    }
    for (VkDescriptorSet& s : finalSet) s = makeSet();
    return pipe.create(vk->device, "bloom", setLayout, 8, error);
}

VkDescriptorSet BloomPass::makeSet() {
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &setLayout;
    VkDescriptorSet s;
    VK_CHECK(vkAllocateDescriptorSets(vk->device, &ai, &s));
    return s;
}

void BloomPass::write(VkDescriptorSet set, const Image& dst, const Image& a, const Image& b, const Image& c) {
    const VkDescriptorImageInfo ii[4] = {{VK_NULL_HANDLE, dst.view, VK_IMAGE_LAYOUT_GENERAL},
                                         {samp, a.view, VK_IMAGE_LAYOUT_GENERAL},
                                         {samp, b.view, VK_IMAGE_LAYOUT_GENERAL},
                                         {samp, c.view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w[4]{};
    for (uint32_t i = 0; i < 4; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[i].pImageInfo = &ii[i];
    }
    vkUpdateDescriptorSets(vk->device, 4, w, 0, nullptr);
}

void BloomPass::setInputs(const Image& glow, const Image& motion) {
    vkDeviceWaitIdle(vk->device);
    VkCommandBuffer cmd = vk->beginOneShot();
    auto make = [&](Image& im, uint32_t w, uint32_t h) {
        vk->destroyImage(im);
        im = vk->createImage(std::max(w, 1u), std::max(h, 1u), VK_FORMAT_R16G16B16A16_SFLOAT,
                             VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        VkContext::imageBarrier(cmd, im.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    };
    const uint32_t w = glow.width / 2, h = glow.height / 2;
    for (Image& im : history) make(im, w, h);
    for (int i = 1; i < kLevels; ++i) make(level[i], w >> i, h >> i);
    vk->endOneShot(cmd);
    for (int i = 0; i < 2; ++i) {
        write(first[i], history[i], glow, history[1 - i], motion);
        write(second[i], level[1], history[i], history[i], history[i]);
    }
    for (int i = 2; i < kLevels; ++i) write(downSet[i], level[i], level[i - 1], level[i - 1], level[i - 1]);
    for (int i = 1; i + 1 < kLevels; ++i) write(upSet[i], level[i], level[i + 1], level[i + 1], level[i + 1]);
    historyValid = false;
}

const Image& BloomPass::record(VkCommandBuffer cmd, int slot, const Image& scene, bool reset) {
    if (out.width != scene.width || out.height != scene.height) {
        vkDeviceWaitIdle(vk->device);
        vk->destroyImage(out);
        out = vk->createImage(scene.width, scene.height, VK_FORMAT_R16G16B16A16_SFLOAT,
                              VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        VkContext::imageBarrier(cmd, out.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_ACCESS_SHADER_WRITE_BIT);
    }
    write(finalSet[slot], out, scene, level[1], history[current]); // este hueco ya no lo usa la GPU
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.pipeline);
    auto pass = [&](VkDescriptorSet set, int mode, const Image& dst) {
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0,
                             nullptr, 0, nullptr);
        const int32_t pc[2] = {mode, reset || !historyValid ? 1 : 0};
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.layout, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cmd, pipe.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        vkCmdDispatch(cmd, (dst.width + 7) / 8, (dst.height + 7) / 8, 1);
    };
    pass(first[current], 0, history[current]);
    pass(second[current], 1, level[1]);
    for (int i = 2; i < kLevels; ++i) pass(downSet[i], 1, level[i]);
    for (int i = kLevels - 2; i >= 1; --i) pass(upSet[i], 2, level[i]);
    pass(finalSet[slot], 3, out);
    historyValid = true;
    current = 1 - current;
    return out;
}

void BloomPass::destroy() {
    if (!vk) return;
    vkDeviceWaitIdle(vk->device);
    for (Image& im : history) vk->destroyImage(im);
    for (Image& im : level) vk->destroyImage(im);
    vk->destroyImage(out);
    vkDestroySampler(vk->device, samp, nullptr);
    pipe.destroy(vk->device);
    vkDestroyDescriptorPool(vk->device, pool, nullptr);
    vkDestroyDescriptorSetLayout(vk->device, setLayout, nullptr);
    vk = nullptr;
}
