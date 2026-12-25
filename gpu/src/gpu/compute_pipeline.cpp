#include "compute_pipeline.h"
#include "vk_context.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string_view>
#include <vector>

#ifndef RT_SHADER_DIR
#define RT_SHADER_DIR "."
#endif

bool ComputePipeline::create(VkDevice device, const char* name, VkDescriptorSetLayout setLayout, uint32_t pushBytes,
                             std::string& error, VkDescriptorSetLayout second) {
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
    const VkDescriptorSetLayout layouts[2] = {setLayout, second};
    plci.setLayoutCount = second ? 2 : 1;
    plci.pSetLayouts = layouts;
    plci.pushConstantRangeCount = pushBytes ? 1 : 0;
    plci.pPushConstantRanges = pushBytes ? &pr : nullptr;
    VK_CHECK(vkCreatePipelineLayout(device, &plci, nullptr, &layout));

    VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpci.stage.module = module;
    cpci.stage.pName = "main";
    cpci.layout = layout;
    // Lo compilado se guarda en ~/.cache/raytracer-dlss, para no repetirlo en cada arranque: el de la ciudad tarda medio minuto. El
    // controlador comprueba que sea de esta tarjeta y de esta versión; si no lo es, compila de nuevo. El nombre lleva el resumen del
    // código: al cambiar el shader cambia el archivo.
    const char* home = std::getenv("HOME");
    const std::string folder = std::string(home ? home : ".") + "/.cache/raytracer-dlss";
    const size_t digest = std::hash<std::string_view>{}({reinterpret_cast<const char*>(code.data()), code.size() * 4});
    const std::string file = folder + "/" + name + "_" + std::to_string(digest) + ".pipeline";
    std::vector<char> saved;
    if (std::ifstream in(file, std::ios::binary); in) saved.assign(std::istreambuf_iterator<char>(in), {});
    VkPipelineCacheCreateInfo pcci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    pcci.initialDataSize = saved.size();
    pcci.pInitialData = saved.data();
    VkPipelineCache cache = VK_NULL_HANDLE;
    VK_CHECK(vkCreatePipelineCache(device, &pcci, nullptr, &cache));
    VK_CHECK(vkCreateComputePipelines(device, cache, 1, &cpci, nullptr, &pipeline));
    size_t bytes = 0;
    if (vkGetPipelineCacheData(device, cache, &bytes, nullptr) == VK_SUCCESS && bytes != saved.size()) {
        std::vector<char> data(bytes);
        std::error_code ec;
        std::filesystem::create_directories(folder, ec);
        // Los de versiones anteriores de este shader ya no sirven.
        for (const auto& e : std::filesystem::directory_iterator(folder, ec))
            if (e.path().extension() == ".pipeline" && e.path().filename().string().rfind(std::string(name) + "_" , 0) == 0 && e.path().string() != file &&
                e.path().filename().string().find_first_not_of("0123456789", std::string(name).size() + 1) == e.path().filename().string().rfind('.')) std::filesystem::remove(e.path(), ec);
        if (vkGetPipelineCacheData(device, cache, &bytes, data.data()) == VK_SUCCESS) {
            std::ofstream out(file + ".tmp", std::ios::binary); // a medias, no
            out.write(data.data(), std::streamsize(bytes));
            out.close();
            std::filesystem::rename(file + ".tmp", file, ec);
        }
    }
    vkDestroyPipelineCache(device, cache, nullptr);
    vkDestroyShaderModule(device, module, nullptr);
    return true;
}

void ComputePipeline::destroy(VkDevice device) {
    if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
    if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
    pipeline = VK_NULL_HANDLE;
    layout = VK_NULL_HANDLE;
}
