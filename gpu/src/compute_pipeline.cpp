#include "compute_pipeline.h"
#include "vk_context.h"

#include <fstream>
#include <vector>

#ifndef RT_SHADER_DIR
#define RT_SHADER_DIR "."
#endif

bool ComputePipeline::create(VkDevice device, const char* name, VkDescriptorSetLayout setLayout, uint32_t pushBytes,
                             std::string& error) {
    const std::string path = std::string(RT_SHADER_DIR) + "/" + name + ".spv";
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) {
        error = "No se encontró el shader " + path;
        return false;
    }
    std::vector<uint32_t> code(size_t(f.tellg()) / 4);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(code.data()), std::streamsize(code.size() * 4));

    VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smci.codeSize = code.size() * 4;
    smci.pCode = code.data();
    VkShaderModule module;
    VK_CHECK(vkCreateShaderModule(device, &smci, nullptr, &module));

    VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, pushBytes};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &setLayout;
    plci.pushConstantRangeCount = pushBytes ? 1 : 0;
    plci.pPushConstantRanges = pushBytes ? &pr : nullptr;
    VK_CHECK(vkCreatePipelineLayout(device, &plci, nullptr, &layout));

    VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpci.stage.module = module;
    cpci.stage.pName = "main";
    cpci.layout = layout;
    VK_CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cpci, nullptr, &pipeline));
    vkDestroyShaderModule(device, module, nullptr);
    return true;
}

void ComputePipeline::destroy(VkDevice device) {
    if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
    if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
    pipeline = VK_NULL_HANDLE;
    layout = VK_NULL_HANDLE;
}
