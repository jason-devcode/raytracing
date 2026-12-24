// El último paso de la imagen (gpu/shaders/bloom.comp): suma el resplandor de las luces y aplica la curva de
// color. Todo lo anterior (raytracer, DLSS, TAA) trabaja con luz lineal sin recortar.
#pragma once
#include "compute_pipeline.h"
#include "look.h"
#include "vk_context.h"

class BloomPass {
public:
    bool init(VkContext& vk, std::string& error);
    void destroy();
    // scene: la imagen ya suavizada, en GENERAL. interior: qué curva de color usar. Devuelve la imagen
    // final en sRGB (en GENERAL).
    const Image& record(VkCommandBuffer cmd, int slot, const Image& scene, bool interior, const Look& look, int frame = 0);
    const Image& output() const { return out; }

private:
    static constexpr int kLevels = 8; // el nivel 0, a la mitad de la resolución de salida
    void resize(uint32_t w, uint32_t h);
    void write(VkDescriptorSet set, const Image& dst, const Image& a, const Image& b);

    VkContext* vk = nullptr;
    Image level[kLevels], out;
    VkSampler samp = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet downSet[kLevels] = {}, upSet[kLevels] = {}; // downSet[0] no se usa: es brightSet
    // Los que leen la escena, que puede cambiar de imagen cada fotograma: uno por fotograma en vuelo.
    VkDescriptorSet brightSet[VkContext::kFramesInFlight] = {}, finalSet[VkContext::kFramesInFlight] = {};
    ComputePipeline pipe;
};
