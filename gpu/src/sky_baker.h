// Cielo con nubes volumétricas horneado en texturas (shaders/clouds.comp).
//
// Tres texturas de 4096x512: la anterior y la actual (el raytracer funde las dos) y la que se
// está calculando, unas filas por fotograma con el viento avanzado. Cuando cambia el sol (día /
// noche) se hornea entera en el mismo fotograma, así la luz de las nubes nunca va desfasada.
#pragma once
#include "compute_pipeline.h"
#include "vk_context.h"
#include "math.h"

class SkyBaker {
public:
    bool init(VkContext& vk, std::string& error);
    void destroy();
    // Graba el horneado de este fotograma (y la barrera para que lo lea el raytracer).
    void bake(VkCommandBuffer cmd, const Vec3& sunDir, const Vec3& sunColor, bool night, float time);

    // Lo que lee el raytracer: la textura actual, la anterior y cuánto de la actual mostrar.
    VkImageView currentView() const { return img[cur].view; }
    VkImageView previousView() const { return img[prev].view; }
    VkSampler sampler() const { return samp; }
    float blend() const { return blendNow; }

private:
    // 4096 de ancho: ~2 píxeles de pantalla por texel (con 1024 eran ~7.5 y se veía pixelado).
    static constexpr uint32_t kW = 4096, kH = 512, kRowsPerFrame = 1;
    VkContext* vk = nullptr;
    Image img[3];
    int prev = 0, cur = 1, next = 2;
    uint32_t row = 0;
    float bakeTime = 0.0f, blendNow = 1.0f;
    Vec3 bakedSun;
    int bakedNight = -1; // -1: todavía no hay nada horneado
    VkSampler samp = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet sets[3] = {};
    ComputePipeline pipe;
};
