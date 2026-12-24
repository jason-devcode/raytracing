// El oleaje fino del mar (shaders/ocean_waves.comp): una FFT por fotograma que deja en dos texturas
// repetibles, con mipmaps, las pendientes de las olas y su altura. Cuatro capas: baldosas de 311, 61,
// 17 y 4,7 m.
#pragma once
#include "compute_pipeline.h"
#include "vk_context.h"

class OceanWaves {
public:
    bool init(VkContext& vk, std::string& error);
    void destroy();
    // Graba las olas del instante time (y sus barreras). Las texturas están siempre en GENERAL.
    void update(VkCommandBuffer cmd, float time);
    VkImageView slopes() const { return tex[0].view; }
    VkImageView heights() const { return tex[1].view; }
    VkSampler sampler() const { return samp; } // repite, trilineal y anisótropo (el mar se ve de refilón)

private:
    static constexpr uint32_t kN = 256, kLayers = 4, kMips = 9;
    struct Texture {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE, top = VK_NULL_HANDLE; // con todos los mips, y sólo el 0 (para escribir)
    } tex[2];
    VkContext* vk = nullptr;
    Buffer work;
    VkSampler samp = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    ComputePipeline pipe;
};
