#include "camera_pass.h"

#include <algorithm>
#include <cmath>

bool CameraPass::init(VkContext& ctx, std::string& error) {
    vk = &ctx;
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK_CHECK(vkCreateSampler(vk->device, &sci, nullptr, &samp));
    VkDescriptorSetLayoutBinding b[kBindings];
    for (uint32_t i = 0; i < kBindings; ++i) b[i] = {i, i == 0 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = kBindings;
    lci.pBindings = b;
    VK_CHECK(vkCreateDescriptorSetLayout(vk->device, &lci, nullptr, &setLayout));
    const uint32_t count = VkContext::kFramesInFlight * kPasses;
    const VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, count}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, (kBindings - 1) * count}};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = count;
    pci.poolSizeCount = 2;
    pci.pPoolSizes = ps;
    VK_CHECK(vkCreateDescriptorPool(vk->device, &pci, nullptr, &pool));
    for (auto& frame : sets)
        for (VkDescriptorSet& s : frame) {
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            ai.descriptorPool = pool;
            ai.descriptorSetCount = 1;
            ai.pSetLayouts = &setLayout;
            VK_CHECK(vkAllocateDescriptorSets(vk->device, &ai, &s));
        }
    return pipe.create(vk->device, "camera", setLayout, 40, error);
}

void CameraPass::write(VkDescriptorSet set, const Image& dst, const Image& scene) {
    const Image* images[kBindings] = {&dst, &scene, &grid[1], &meter, &shafts};
    VkDescriptorImageInfo ii[kBindings];
    VkWriteDescriptorSet w[kBindings]{};
    for (uint32_t i = 0; i < kBindings; ++i) {
        ii[i] = {i ? samp : VK_NULL_HANDLE, images[i]->view, VK_IMAGE_LAYOUT_GENERAL};
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        w[i].pImageInfo = &ii[i];
    }
    vkUpdateDescriptorSets(vk->device, kBindings, w, 0, nullptr);
}

void CameraPass::resize(uint32_t w, uint32_t h) {
    vkDeviceWaitIdle(vk->device);
    VkCommandBuffer cmd = vk->beginOneShot();
    const auto make = [&](Image& im, uint32_t iw, uint32_t ih) {
        vk->destroyImage(im);
        im = vk->createImage(iw, ih, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        VkContext::imageBarrier(cmd, im.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    };
    make(out, w, h);
    for (Image& g : grid) make(g, 96, 54);
    make(meter, 1, 1);
    make(glare, std::max(w / 4, 1u), std::max(h / 4, 1u));
    make(shafts, std::max(w / 4, 1u), std::max(h / 4, 1u));
    vk->endOneShot(cmd);
}

const Image& CameraPass::record(VkCommandBuffer cmd, int slot, const Image& scene, const Look& look, float exposure, float dt, bool jump, const Sun& sun) {
    if (out.width != scene.width || out.height != scene.height) {
        resize(scene.width, scene.height);
        jump = true; // el fotómetro está recién creado
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.pipeline);
    int used = 0;
    const auto pass = [&](int mode, const Image& dst, const Image& from) {
        const VkDescriptorSet set = sets[slot][used++];
        write(set, dst, from);
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
        const struct {
            int32_t mode;
            float adapt, exposure, automatic, local, rays, sharpness, sunX, sunY, sun;
        } pc{mode, jump ? 1.0f : 1.0f - std::exp(-2.8f * dt), exposure, 0.62f * look.autoExposure, look.localLight, look.sunRays, look.sharpness, sun.x, sun.y, sun.strength};
        static_assert(sizeof pc == 40);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.layout, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cmd, pipe.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cmd, (dst.width + 7) / 8, (dst.height + 7) / 8, 1);
    };
    pass(0, grid[0], scene);
    pass(2, meter, grid[0]);
    pass(1, grid[1], grid[0]);
    pass(3, glare, scene);
    pass(4, shafts, glare);
    pass(5, out, scene);
    return out;
}

void CameraPass::destroy() {
    if (!vk) return;
    vkDeviceWaitIdle(vk->device);
    for (Image* im : {&out, &grid[0], &grid[1], &meter, &glare, &shafts}) vk->destroyImage(*im);
    vkDestroySampler(vk->device, samp, nullptr);
    pipe.destroy(vk->device);
    vkDestroyDescriptorPool(vk->device, pool, nullptr);
    vkDestroyDescriptorSetLayout(vk->device, setLayout, nullptr);
    vk = nullptr;
}
