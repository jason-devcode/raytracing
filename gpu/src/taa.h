// Pasada de TAA (antialiasing temporal): ver gpu/shaders/taa.comp.
//
// El historial son dos imágenes que se alternan ("ping-pong"): cada fotograma lee la que
// escribió el anterior y escribe en la otra.
#pragma once
#include "vk_context.h"

class TaaPass {
public:
    bool init(VkContext& vk, std::string& error);
    void destroy();
    // (Re)crea el historial al tamaño de las entradas y las enlaza. Llamar cuando cambie la
    // resolución de render.
    void setInputs(const Image& color, const Image& motion);
    // Graba la pasada. Las entradas deben estar en GENERAL (recién escritas por el raytracer).
    // Devuelve la imagen con el resultado (en GENERAL).
    const Image& record(VkCommandBuffer cmd, bool reset);

private:
    VkContext* vk = nullptr;
    Image history[2];
    int current = 0; // índice del historial que se escribe en este fotograma
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet sets[2] = {};
    VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    uint32_t width = 0, height = 0;
    bool historyValid = false;
};
