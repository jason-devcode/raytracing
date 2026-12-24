// Cielo con nubes volumétricas horneado en texturas (shaders/clouds.comp).
//
// Tres texturas: la anterior y la actual (el raytracer funde las dos) y la que se está
// calculando, unas filas por fotograma. El viento no espera a que haya una nueva: el raytracer
// desplaza cada textura según su antigüedad (cloudCoord en rt/sky.glsl). Cuando cambia el sol
// (día / noche) hace falta un cielo nuevo ya, así que se hornea uno provisional en el mismo
// fotograma (1 de cada 64 texels, ~35 ms) y enseguida el definitivo, en un par de segundos:
// entero de golpe, la imagen se congelaría un momento.
#pragma once
#include "compute_pipeline.h"
#include "vk_context.h"
#include "math.h"

class SkyBaker {
public:
    bool init(VkContext& vk, std::string& error);
    void destroy();
    // Al empezar el fotograma: qué texturas se ven y cuánto de cada una. Si ha cambiado el sol,
    // graba el cielo provisional (y su barrera). phase: 0 de día, 1 de noche, -1 al atardecer.
    void update(VkCommandBuffer cmd, const Vec3& sunDir, const Vec3& sunColor, float phase, float time);
    // Con el reloj en marcha la luz cambia poco a poco: no hay cielo provisional (salvo de un salto) sino que
    // se hornea seguido, y mientras, el raytracer corrige el color de las nubes ya horneadas (tint).
    struct Light {
        Vec3 dir, color, sky, horizon, ground;
        float phase = 0;
        bool clock = false;
    };
    void update(VkCommandBuffer cmd, const Light& l, bool jump, float time);
    void forget() { any = false; } // que el próximo update() empiece de cero
    float clear = 0; // 0: las nubes de siempre; 1: casi ninguna. Al cambiarlo hay que pasar jump
    Vec3 currentTint() const { return tint(cur); }
    Vec3 previousTint() const { return tint(prev); }
    // Graba las filas que tocan de la siguiente textura, que nadie lee todavía. Llamar justo antes
    // de trazar, sin barrera en medio: la GPU hace las dos cosas a la vez. Tiene que haber una
    // barrera de escritura a lectura antes de trazar el fotograma siguiente.
    void bakeRows(VkCommandBuffer cmd);

    // Lo que lee el raytracer: la textura actual, la anterior y cuánto de la actual mostrar.
    VkImageView currentView() const { return img[cur].view; }
    VkImageView previousView() const { return img[prev].view; }
    // A qué distancia están las nubes de cada una (para moverlas con el viento).
    VkImageView currentDistance() const { return dist[cur].view; }
    VkImageView previousDistance() const { return dist[prev].view; }
    VkSampler sampler() const { return samp; }
    // Lo que refleja el mar lejano, por rumbos (sea_sky.comp).
    VkImageView seaView() const { return sea.view; }
    VkSampler repeatSampler() const { return noiseSamp; }
    float blend() const { return blendNow; }
    // Segundos de viento entre lo que hay en cada textura y ahora (negativo: se horneó adelantada).
    float currentAge() const { return now - bakedAt[cur]; }
    float previousAge() const { return now - bakedAt[prev]; }

private:
    void dispatchRows(VkCommandBuffer cmd, int target, uint32_t row0, uint32_t rows, uint32_t block = 1);
    // ~21 texels por grado en todas direcciones: 1 por píxel de pantalla a 1080p.
    static constexpr uint32_t kW = 3072, kH = 3072;
    static constexpr uint32_t kDraftBlock = 8; // lado de los bloques del cielo provisional
    static constexpr uint32_t kFastRows = 32;  // filas por fotograma del definitivo que lo sustituye
    static constexpr int kFadeFrames = 30;     // y en cuántos fotogramas aparece
    static constexpr float kPeriod = 100.0f; // segundos en rehacerse
    VkContext* vk = nullptr;
    Image img[3], dist[3];
    static constexpr uint32_t kNoiseSize = 128;
    Image noise; // ruido 3D del que salen las nubes (cloud_noise.comp), calculado al arrancar
    static constexpr uint32_t kMapSize = 1024;
    Image map; // dónde hay nubes (cloud_map.comp): uno nuevo para cada cielo
    VkSampler noiseSamp = VK_NULL_HANDLE;
    int prev = 0, cur = 1, next = 2;
    uint32_t row = 0;
    bool draft = false; // se está viendo el provisional
    int fade = 0;       // fotogramas que quedan para que aparezca el definitivo
    float rowsDue = 0.0f; // filas que tocan ya (con fracción: a 120 fps, menos de una por fotograma)
    float bakedAt[3] = {0, 0, 0}; // para qué instante está horneada cada una
    float now = 0.0f, blendNow = 1.0f;
    Light live, baked[3]; // la luz de ahora y con la que se horneó (o se está horneando) cada textura
    bool any = false, follow = false;
    static constexpr float kFollowRows = 9.0f; // filas por fotograma cuando el sol se mueve
    Vec3 tint(int i) const;
    VkSampler samp = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet sets[5] = {}; // las salidas: 3 texturas del cielo, el ruido y el mapa
    VkDescriptorSet seaSets[3][3] = {}; // [actual][anterior]
    Image sea;
    void averageForSea(VkCommandBuffer cmd);
    void makeMap(VkCommandBuffer cmd, float time);
    ComputePipeline pipe, mapPipe, seaPipe;
};
