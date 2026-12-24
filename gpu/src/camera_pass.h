// La cámara (gpu/shaders/camera.comp): exposición automática que se adapta con el tiempo, ajuste local de luces y sombras, rayos de
// sol y nitidez. Va entre el suavizado (DLSS) y el revelado (bloom.h).
#pragma once
#include "compute_pipeline.h"
#include "look.h"
#include "vk_context.h"

class CameraPass {
public:
    bool init(VkContext& vk, std::string& error);
    void destroy();
    struct Sun {
        float x = 0.5f, y = 0.5f, strength = 0; // en la imagen (0..1), y 0 si no se ve
    };
    // scene: luz lineal, en GENERAL. exposure: la que aplicará luego el revelado. jump: que se adapte de golpe.
    const Image& record(VkCommandBuffer cmd, int slot, const Image& scene, const Look& look, float exposure, float dt, bool jump, const Sun& sun);

private:
    static constexpr int kBindings = 5, kPasses = 7;
    void resize(uint32_t w, uint32_t h);
    void write(VkDescriptorSet set, const Image& dst, const Image& scene);

    VkContext* vk = nullptr;
    Image out, grid[2], meter, glare, shafts;
    VkSampler samp = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet sets[VkContext::kFramesInFlight][kPasses] = {};
    ComputePipeline pipe;
};
