// El resplandor de las luces (ver gpu/shaders/bloom.comp): extiende en un halo la luz que pasa del
// blanco y la suma a la imagen final, a la resolución de salida.
#pragma once
#include "compute_pipeline.h"
#include "vk_context.h"

class BloomPass {
public:
    bool init(VkContext& vk, std::string& error);
    void destroy();
    // glow: la luz que se sale del blanco (GpuRenderer::glow()), a resolución de render. Llamar cuando
    // cambie de tamaño.
    void setInputs(const Image& glow, const Image& motion);
    // scene: la imagen ya suavizada, en GENERAL. Devuelve la imagen con el resplandor (en GENERAL).
    const Image& record(VkCommandBuffer cmd, int slot, const Image& scene, bool reset);
    const Image& output() const { return out; }

private:
    static constexpr int kLevels = 7; // el nivel 0 está a la mitad de resolución
    VkDescriptorSet makeSet();
    void write(VkDescriptorSet set, const Image& dst, const Image& a, const Image& b, const Image& c);

    VkContext* vk = nullptr;
    Image history[2], level[kLevels], out; // level[0] no se usa: es history[current]
    int current = 0;
    bool historyValid = false;
    VkSampler samp = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet first[2] = {}, second[2] = {}, downSet[kLevels] = {}, upSet[kLevels] = {};
    VkDescriptorSet finalSet[VkContext::kFramesInFlight] = {}; // la escena puede cambiar de imagen cada fotograma
    ComputePipeline pipe;
};
