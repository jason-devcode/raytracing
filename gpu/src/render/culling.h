// Qué objetos se notan desde la cámara: se miran de 16 en 16 (o de 8 en 8, según la CPU) y el resultado es una máscara de bits.
#pragma once
#include "math.h"
#include "raytracer.h"

#include <cstddef>
#include <cstdint>

// El cono que envuelve lo que ve la cámara.
struct ViewCone {
    Vec3 pos, dir;
    float sine = 0, cosine = 1;
    explicit ViewCone(const Camera& c);
    bool sees(const Vec3& center, float radius) const;
};

// Se queda lo que mide más de `small` veces su distancia. Lo que no se ve sigue contando para los reflejos y las sombras, pero con
// menos detalle.
struct CullRule {
    ViewCone view;
    bool visible = true; // si el grupo entero está fuera del cono, ni se mira
    float seen = 0.0014f, near = 0.004f, far = 0.016f;
    float nearDistance = 60.0f;
};

// Esferas envolventes en columnas. keep: un bit por objeto, (n + 63) / 64 palabras. Las columnas tienen que poder leerse hasta el
// siguiente múltiplo de 16.
void cull(const float* x, const float* y, const float* z, const float* radius, size_t n, const CullRule& rule, uint64_t* keep);
