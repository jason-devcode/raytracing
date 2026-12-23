#include "taa.h"

#include <fstream>
#include <vector>

#ifndef RT_TAA_SHADER_PATH
#define RT_TAA_SHADER_PATH "taa.spv"
#endif

struct TaaPush {
    int32_t size[2];
    float blend;
    int32_t reset;
};

bool TaaPass::init(VkContext& ctx, std::string& error) {
    vk = &ctx;
    VkDescriptorSetLayoutBinding b[4]{};
    for (uint32_t i = 0; i < 4; ++i) {
        b[i].binding = i;
        b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 4;
    lci.pBindings = b;
    VK_CHECK(vkCreateDescriptorSetLayout(vk->device, &lci, nullptr, &setLayout));
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = 2;
    pci.poolSizeCount = 1;
    pci.pPoolSizes = &ps;
    VK_CHECK(vkCreateDescriptorPool(vk->device, &pci, nullptr, &pool));
    VkDescriptorSetLayout layouts[2] = {setLayout, setLayout};
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool;
    ai.descriptorSetCount = 2;
    ai.pSetLayouts = layouts;
    VK_CHECK(vkAllocateDescriptorSets(vk->device, &ai, sets));

    std::ifstream f(RT_TAA_SHADER_PATH, std::ios::binary | std::ios::ate);
    if (!f) {
        error = std::string("No se encontró el shader ") + RT_TAA_SHADER_PATH;
        return false;
    }
    std::vector<uint32_t> code(size_t(f.tellg()) / 4);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(code.data()), std::streamsize(code.size() * 4));
    VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smci.codeSize = code.size() * 4;
    smci.pCode = code.data();
    VkShaderModule module;
    VK_CHECK(vkCreateShaderModule(vk->device, &smci, nullptr, &module));
    VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(TaaPush)};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &setLayout;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pr;
    VK_CHECK(vkCreatePipelineLayout(vk->device, &plci, nullptr, &pipeLayout));
    VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpci.stage.module = module;
    cpci.stage.pName = "main";
    cpci.layout = pipeLayout;
    VK_CHECK(vkCreateComputePipelines(vk->device, VK_NULL_HANDLE, 1, &cpci, nullptr, &pipeline));
    vkDestroyShaderModule(vk->device, module, nullptr);
    return true;
}

void TaaPass::setInputs(const Image& color, const Image& motion) {
    vkDeviceWaitIdle(vk->device);
    if (color.width != width || color.height != height) {
        for (Image& h : history) vk->destroyImage(h);
        width = color.width;
        height = color.height;
        for (Image& h : history)
            h = vk->createImage(width, height, VK_FORMAT_R16G16B16A16_SFLOAT,
                                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        // Dejar el historial en GENERAL desde el principio.
        VkCommandBuffer cmd = vk->beginOneShot();
        for (Image& h : history)
            VkContext::imageBarrier(cmd, h.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                    VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        vk->endOneShot(cmd);
    }
    // sets[i]: escribe en history[i] y lee del otro.
    for (int i = 0; i < 2; ++i) {
        VkDescriptorImageInfo ii[4] = {{VK_NULL_HANDLE, color.view, VK_IMAGE_LAYOUT_GENERAL},
                                       {VK_NULL_HANDLE, motion.view, VK_IMAGE_LAYOUT_GENERAL},
                                       {VK_NULL_HANDLE, history[1 - i].view, VK_IMAGE_LAYOUT_GENERAL},
                                       {VK_NULL_HANDLE, history[i].view, VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet wr[4]{};
        for (uint32_t k = 0; k < 4; ++k) {
            wr[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[k].dstSet = sets[i];
            wr[k].dstBinding = k;
            wr[k].descriptorCount = 1;
            wr[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            wr[k].pImageInfo = &ii[k];
        }
        vkUpdateDescriptorSets(vk->device, 4, wr, 0, nullptr);
    }
    historyValid = false;
}

const Image& TaaPass::record(VkCommandBuffer cmd, bool reset) {
    // Esperar a que el raytracer (y el TAA del fotograma anterior) terminen de escribir.
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);

    TaaPush pc{{int32_t(width), int32_t(height)}, 0.1f, (reset || !historyValid) ? 1 : 0};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeLayout, 0, 1, &sets[current], 0, nullptr);
    vkCmdPushConstants(cmd, pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cmd, (width + 7) / 8, (height + 7) / 8, 1);
    historyValid = true;

    const Image& out = history[current];
    current = 1 - current;
    return out;
}

void TaaPass::destroy() {
    if (!vk) return;
    vkDeviceWaitIdle(vk->device);
    for (Image& h : history) vk->destroyImage(h);
    vkDestroyPipeline(vk->device, pipeline, nullptr);
    vkDestroyPipelineLayout(vk->device, pipeLayout, nullptr);
    vkDestroyDescriptorPool(vk->device, pool, nullptr);
    vkDestroyDescriptorSetLayout(vk->device, setLayout, nullptr);
    vk = nullptr;
}
