// Qué triángulos recortados por alfa (hojas, vallas) son en realidad macizos o están vacíos del todo.
//
// Cada vez que un rayo cruza un triángulo recortado, el hardware se para y le pregunta al shader, que lee la textura. Al cargar se mira
// el alfa que cubre cada uno: los vacíos se tiran y los macizos pasan a ser corrientes. Es conservador: ante la duda, se pregunta, y
// por eso la imagen sale igual.
//
// (Medido en una RTX 3060 y descartado: los micromapas de opacidad, VK_EXT_opacity_micromap, que ahí emula el controlador, 0 %; y partir
// los triángulos hasta que cada trozo sea macizo o hueco, un 2 % a cambio de triplicar la geometría.)
#pragma once
#include "bc7.h"

#include <cstdint>
#include <vector>

// El alfa de una textura en bits, 64 téxeles por palabra: así se mira una región entera con unas pocas operaciones.
class AlphaBits {
public:
    AlphaBits() = default;
    AlphaBits(uint32_t w, uint32_t h, const uint8_t* alpha);
    enum State : uint8_t { Empty = 0, Solid = 1, Unknown = 3 };
    // Lo que hay en los téxeles [x0, x1] x [y0, y1]. La textura se repite: valen coordenadas de fuera.
    State region(int x0, int y0, int x1, int y1) const;
    // Lo que puede salir al leerla con filtro bilineal en ese rectángulo de UV.
    State sample(float u0, float v0, float u1, float v1) const;
    uint32_t width() const { return w; }
    uint32_t height() const { return h; }

private:
    bool row(const std::vector<uint64_t>& bits, uint32_t y, uint32_t x, uint32_t n, bool all) const;
    uint32_t w = 0, h = 0, stride = 0;
    std::vector<uint64_t> surely, maybe; // seguro que es macizo; puede que lo sea
};

// Los dos primeros niveles de mip: el shader no lee más allá al decidir un recorte.
struct AlphaLevels {
    AlphaBits level[2];
    explicit AlphaLevels(const Bc7Texture& t);
    explicit AlphaLevels(const RgbaImage& img);
};

// Lo que hay en un triángulo. uv: sus tres esquinas, ya con la transformación de su textura.
AlphaBits::State triangleOpacity(const float uv[6], const AlphaLevels& alpha);
