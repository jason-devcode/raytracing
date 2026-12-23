// Puente entre los buffers del raytracer (en RAM) y DLSS (en la GPU).
//
// Toda la parte de Vulkan y NVIDIA NGX vive en dlss_bridge.cpp, para que el
// raytracer no sepa nada de la GPU. Aquí no se dibuja nada con Vulkan: sólo se
// suben imágenes, se llama a DLSS y se descarga el resultado.
#pragma once
#include "raytracer.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

enum class DlssQuality { UltraPerformance, Performance, Balanced, Quality, DLAA };
const char* dlssQualityName(DlssQuality q);

class DlssUpscaler {
public:
    DlssUpscaler();
    ~DlssUpscaler();

    // Inicializa Vulkan + NGX y comprueba que DLSS está disponible.
    bool init(std::string& error);

    // Crea (o recrea) DLSS para una resolución de salida y un modo de calidad.
    // Después, renderWidth()/renderHeight() dicen a qué resolución debe renderizar la CPU.
    bool configure(int outWidth, int outHeight, DlssQuality quality, std::string& error);
    int renderWidth() const;
    int renderHeight() const;
    int outputWidth() const;
    int outputHeight() const;

    // Sube los buffers, ejecuta DLSS y deja el resultado en outRGBA8 (outW*outH*4 bytes).
    // jitter: el mismo desplazamiento sub-píxel que usó el raytracer, en píxeles de render.
    // reset: true cuando la imagen cambia por completo (descarta el historial temporal).
    bool upscale(const FrameBuffers& in, float jitterX, float jitterY, bool reset,
                 std::vector<uint8_t>& outRGBA8, std::string& error);

    // Lo mismo partido en dos, para solapar CPU y GPU:
    //   submit(): sube el fotograma y lanza DLSS en la GPU, sin esperar.
    //   finish(): espera a que la GPU termine y entrega el resultado.
    // Entre ambas llamadas, `in` ya se puede reutilizar (se copió al enviarlo).
    bool submit(const FrameBuffers& in, float jitterX, float jitterY, bool reset, std::string& error);
    bool finish(std::vector<uint8_t>& outRGBA8, std::string& error);
    bool inFlight() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
