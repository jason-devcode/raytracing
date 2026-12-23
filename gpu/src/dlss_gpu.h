// DLSS para la versión GPU: usa el mismo dispositivo Vulkan que el raytracer y lee
// directamente sus imágenes (color, profundidad, motion vectors). A diferencia de la
// versión CPU, no hay subidas ni descargas: todo se graba en el mismo comando del fotograma.
#pragma once
#include "vk_context.h"

struct NVSDK_NGX_Parameter;
struct NVSDK_NGX_Handle;

enum class DlssMode { UltraPerformance, Performance, Balanced, Quality, DLAA };
const char* dlssModeName(DlssMode m);

// Red neuronal de DLSS ("preset"). El SDK 310 elige por defecto, en modo Performance, el
// transformer más nuevo (M): el de más calidad pero ~3.4 ms a 1080p en una RTX 3060 portátil.
// K es el transformer recomendado por NVIDIA (~1.9 ms) y E la red convolucional (CNN) de
// DLSS 2/3 (~1 ms, algo más de estela en lo que se mueve).
enum class DlssPreset { K, M, E };
const char* dlssPresetName(DlssPreset p);

class DlssGpu {
public:
    bool init(VkContext& vk, std::string& error);
    void destroy();

    // Crea la "feature" DLSS para una salida y un modo. Dice a qué resolución renderizar.
    bool configure(uint32_t outW, uint32_t outH, DlssMode mode, std::string& error);
    void setPreset(DlssPreset p) { preset = p; } // se aplica en el siguiente configure()
    uint32_t renderWidth() const { return renderW; }
    uint32_t renderHeight() const { return renderH; }
    const Image& output() const { return out; }

    // Graba DLSS en cmd. Las entradas deben estar en layout GENERAL (las escribió el shader);
    // la salida queda en GENERAL. jitter: el desplazamiento del rayo, en píxeles de render.
    void evaluate(VkCommandBuffer cmd, const Image& color, const Image& depth, const Image& motion, float jitterX,
                  float jitterY, bool reset);

private:
    VkContext* vk = nullptr;
    NVSDK_NGX_Parameter* params = nullptr;
    NVSDK_NGX_Handle* feature = nullptr;
    bool ngxReady = false;
    uint32_t renderW = 0, renderH = 0;
    float sharpness = 0.0f;
    DlssPreset preset = DlssPreset::K;
    Image out;
};
