// El suelo calculado, guardado un rato: un mapa de alturas de todo lo que se está viendo, en nueve niveles de detalle (de 0,04 mm a 1 cm por
// punto) que siguen a la cámara. Es lo que hacen las texturas virtuales, pero lo que falta no se lee del disco: se calcula
// (shaders/ground_bake.comp).
//
// Cada nivel es una ventana de 2048 x 2048 puntos en baldosas de 64. Al moverse, sólo se calculan las baldosas nuevas, unas cuantas por
// fotograma y primero las menos finas: mientras llegan las otras, el shader usa el nivel que haya. Quieto, no cuesta nada.
//
// Así el rayo lee en vez de calcular, y puede permitirse muchos pasos, y que hasta el grano más fino haga sombra.
#pragma once
#include "compute_pipeline.h"
#include "raytracer.h"
#include "vk_context.h"

#include <cstdint>
#include <vector>

class GroundCache {
public:
    static constexpr int kLevels = 9, kSide = 2048, kTile = 64, kAcross = kSide / kTile, kBudget = 96; // los mismos en rt/ground_cache.glsl
    static constexpr float kFinest = 0.00004f; // metros por punto en el nivel 0

    bool init(VkContext& vk, VkDescriptorSetLayout frameSet, std::string& error);
    void destroy();
    VkDescriptorSetLayout layout() const { return setLayout; }
    VkDescriptorSet set(int slot) const { return slots[slot].set; }
    // Decide qué baldosas hacen falta y graba su cálculo. look: si cambia, todo lo guardado deja de valer. pixel: el ángulo de un píxel.
    void update(VkCommandBuffer cmd, int slot, VkDescriptorSet frame, const Camera& camera, float pixel, uint64_t look);
    int lastBaked() const { return baked; }

private:
    struct Slot {
        Buffer data; // la tabla (qué baldosa hay en cada hueco) y los encargos de este fotograma
        VkDescriptorSet set = VK_NULL_HANDLE;
    };
    struct Job {
        int32_t x, y, level;
        float order;
    };
    VkContext* vk = nullptr;
    Image heights;
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    ComputePipeline bake;
    Slot slots[VkContext::kFramesInFlight];
    std::vector<uint32_t> table;
    std::vector<Job> jobs;
    uint64_t shown = 0;
    int baked = 0;
};
