// Pipelines de cómputo: lo que repetían igual el raytracer, las nubes, el TAA y el panel
// (leer el SPIR-V, crear el layout con un descriptor set y push constants opcionales, y el
// pipeline). Los .spv salen de shaders/*.comp al compilar (ver CMakeLists.txt).
#pragma once
#include <vulkan/vulkan.h>

#include <cstdint>
#include <string>

struct ComputePipeline {
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;

    // name: el shader sin extensión ("raytrace" -> <dir de compilación>/raytrace.spv).
    // pushBytes: tamaño de las push constants (0 = ninguna).
    bool create(VkDevice device, const char* name, VkDescriptorSetLayout setLayout, uint32_t pushBytes,
                std::string& error, VkDescriptorSetLayout second = VK_NULL_HANDLE); // second: el set 1, si lo hay
    void destroy(VkDevice device);
};
