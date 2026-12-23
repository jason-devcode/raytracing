// Texturas procedurales para las esferas: se calculan con fórmulas, sin imágenes.
//
// Cada esfera elige un tipo de textura, dos colores y una orientación a partir de una
// semilla (su hash), así que todas son distintas y no hace falta guardar nada.
//
// Igual que el tablero del suelo, las texturas se FILTRAN con el ray cone: se promedia el
// patrón sobre la zona de la esfera que cubre el píxel. Sin esto, una esfera lejana con
// franjas finas sería ruido que parpadea (y DLSS lo empeoraría).
#pragma once
#include "math.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace tex {

inline uint32_t mix(uint32_t h) {
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
    return h;
}
inline float rnd(uint32_t seed, uint32_t k) { return float(mix(seed + k * 0x9e3779b9u) >> 8) * (1.0f / 16777216.0f); }

inline float fract(float x) { return x - std::floor(x); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float smoothstep(float a, float b, float x) {
    float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Onda cuadrada filtrada: promedio de "1 si fract(x) < 0.5" sobre [x - w/2, x + w/2].
// La integral de una onda cuadrada es una rampa con escalones (I), así que el promedio
// exacto es (I(x+w/2) - I(x-w/2)) / w. Es la misma idea que el tablero filtrado.
inline float squareFiltered(float x, float w) {
    if (w < 1e-4f) return fract(x) < 0.5f ? 1.0f : 0.0f;
    if (w > 4.0f) return 0.5f; // la huella cubre muchas franjas: sólo se ve la media
    auto I = [](float t) { return std::floor(t) * 0.5f + std::min(fract(t), 0.5f); };
    return (I(x + 0.5f * w) - I(x - 0.5f * w)) / w;
}

// Ruido de valor 3D (interpolación suave entre valores aleatorios en una rejilla) y fbm
// (varias "octavas" de ruido sumadas, cada una el doble de fina). Sólo se suman las
// octavas más gruesas que la huella del píxel: es el "mipmapping" del ruido.
inline float hash3(int x, int y, int z) {
    uint32_t h = uint32_t(x) * 0x8da6b343u ^ uint32_t(y) * 0xd8163841u ^ uint32_t(z) * 0xcb1ab31fu;
    return float(mix(h) >> 8) * (1.0f / 16777216.0f);
}
inline float valueNoise(const Vec3& p) {
    int ix = int(std::floor(p.x)), iy = int(std::floor(p.y)), iz = int(std::floor(p.z));
    float fx = p.x - ix, fy = p.y - iy, fz = p.z - iz;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy); fz = fz * fz * (3 - 2 * fz);
    auto L = [](float a, float b, float t) { return a + (b - a) * t; };
    float x00 = L(hash3(ix, iy, iz), hash3(ix + 1, iy, iz), fx);
    float x10 = L(hash3(ix, iy + 1, iz), hash3(ix + 1, iy + 1, iz), fx);
    float x01 = L(hash3(ix, iy, iz + 1), hash3(ix + 1, iy, iz + 1), fx);
    float x11 = L(hash3(ix, iy + 1, iz + 1), hash3(ix + 1, iy + 1, iz + 1), fx);
    return L(L(x00, x10, fy), L(x01, x11, fy), fz);
}
inline float fbm(Vec3 p, float footprint) {
    float sum = 0.0f, amp = 0.5f, norm = 0.0f;
    for (int o = 0; o < 5; ++o) {
        if (footprint > 0.5f) break; // esta octava ya es más fina que el píxel
        sum += amp * valueNoise(p);
        norm += amp;
        p = p * 2.03f;
        footprint *= 2.03f;
        amp *= 0.5f;
    }
    return norm > 0 ? sum / norm : 0.5f; // sin octavas visibles: el valor medio
}

enum Kind { Bands, BeachBall, Checker, Dots, Marble, GasGiant, kNumKinds };

// Color de una paleta de pigmentos naturales (h en [0, 1) elige uno). Antes era un tono
// cualquiera mezclado con mucho gris claro (0.55 + 0.45·cos), que daba colores caramelo
// pastel. Valores de albedo en lineal. Igual que naturalColor() en textures.glsl.
inline Vec3 naturalColor(float h) {
    static const Vec3 kPalette[10] = {
        Vec3(0.55f, 0.20f, 0.10f), // terracota
        Vec3(0.65f, 0.45f, 0.12f), // ocre
        Vec3(0.30f, 0.36f, 0.12f), // oliva
        Vec3(0.38f, 0.48f, 0.36f), // salvia
        Vec3(0.08f, 0.14f, 0.32f), // azul marino
        Vec3(0.06f, 0.30f, 0.32f), // verde azulado
        Vec3(0.38f, 0.06f, 0.10f), // burdeos
        Vec3(0.80f, 0.74f, 0.60f), // crema
        Vec3(0.28f, 0.32f, 0.38f), // pizarra
        Vec3(0.60f, 0.28f, 0.12f), // óxido
    };
    h -= std::floor(h);
    return kPalette[std::min(9, int(h * 10.0f))];
}

// Aplica la textura de la esfera `seed` en el punto con normal `n` (mundo).
//   rd: dirección del rayo, coneWidth: anchura del ray cone en el impacto, radius: radio.
//   albedo / reflectivity: entran con el material base de la esfera y salen texturizados.
// uvDir: dirección (desde el centro del objeto) que se proyecta sobre la textura esférica.
// En una esfera es la propia normal; en una tetera, la dirección del punto en espacio del
// objeto, así la textura va pegada a ella aunque gire.
inline void apply(uint32_t seed, const Vec3& uvDir, const Vec3& n, const Vec3& rd, float coneWidth, float radius,
                  Vec3& albedo, float& reflectivity) {
    // 1) Orientación propia de la esfera: un "polo" aleatorio y una base ortonormal.
    float a = rnd(seed, 1) * 6.2831853f, b = std::acos(1.0f - 2.0f * rnd(seed, 2));
    Vec3 pole(std::sin(b) * std::cos(a), std::cos(b), std::sin(b) * std::sin(a));
    Vec3 e1 = normalize(cross(std::fabs(pole.y) < 0.9f ? Vec3(0, 1, 0) : Vec3(1, 0, 0), pole));
    Vec3 e2 = cross(pole, e1);
    Vec3 p(dot(uvDir, e1), dot(uvDir, pole), dot(uvDir, e2)); // punto de la esfera unidad, en su orientación

    // 2) Coordenadas esféricas: u = longitud (vueltas), v = latitud (0 polo norte, 1 sur).
    // ¡Ojo! Por redondeo, p.y puede valer 1.0000001 justo en el polo. Entonces
    // sqrt(1 - p.y²) sería la raíz de un negativo = NaN, y std::max(NaN, x) devuelve NaN.
    // Ese NaN acababa en el color y hacía reventar el programa. Por eso se acota aquí.
    const float py = std::clamp(p.y, -1.0f, 1.0f);
    const float sinLat = std::sqrt(std::max(0.0f, 1.0f - py * py)); // radio del paralelo
    float u = std::atan2(p.z, p.x) * 0.15915494f + 0.5f;
    float v = std::acos(py) * 0.31830989f;

    // 3) Huella del píxel sobre la esfera unidad. Se alarga en ángulo rasante (como el suelo).
    float graze = std::max(std::fabs(dot(rd, n)), 0.15f);
    float w = coneWidth / (radius * graze);                       // en radianes sobre la superficie
    float dv = w * 0.31830989f;                                    // en unidades de v
    float du = w * 0.15915494f / std::max(sinLat, 0.05f); // u se estrecha en los polos

    // 4) Dos colores: el base de la esfera y otro (blanco, oscuro o el complementario).
    Vec3 c1 = albedo, c2;
    float pick = rnd(seed, 3);
    if (pick < 0.35f) c2 = Vec3(0.92f, 0.92f, 0.9f);
    else if (pick < 0.6f) c2 = Vec3(0.08f, 0.08f, 0.1f);
    else c2 = naturalColor(rnd(seed, 4));

    // 5) El patrón: m en [0, 1], 0 = color 1, 1 = color 2.
    float m = 0.0f;
    const Kind kind = Kind(mix(seed ^ 0xabcdu) % kNumKinds);
    switch (kind) {
        case Bands: { // franjas de latitud
            float n = 3.0f + std::floor(rnd(seed, 5) * 6.0f);
            m = squareFiltered(v * n, dv * n);
        } break;
        case BeachBall: { // gajos de longitud
            float n = 2.0f + std::floor(rnd(seed, 5) * 5.0f);
            m = squareFiltered(u * n, du * n);
        } break;
        case Checker: { // tablero en (u, v)
            float nu = 4.0f + 2.0f * std::floor(rnd(seed, 5) * 5.0f), nv = nu * 0.5f;
            float s1 = squareFiltered(u * nu, du * nu), s2 = squareFiltered(v * nv, dv * nv);
            m = s1 + s2 - 2.0f * s1 * s2; // "o uno o el otro", con valores intermedios al filtrar
        } break;
        case Dots: { // lunares: distancia al centro de cada celda, con borde suavizado
            float nu = 8.0f + std::floor(rnd(seed, 5) * 8.0f), nv = nu * 0.5f;
            float s = std::max(sinLat, 0.05f);
            float cu = (fract(u * nu) - 0.5f) / nu * s * 2.0f, cv = (fract(v * nv) - 0.5f) / nv;
            float d = std::sqrt(cu * cu + cv * cv) * nv; // en "celdas"
            float edge = std::max(dv * nv, 0.02f);
            m = 1.0f - smoothstep(0.28f - edge, 0.28f + edge, d);
            // Si las celdas son más pequeñas que el píxel, sólo queda la proporción de lunar.
            m = lerpf(m, 0.28f * 0.28f * 3.14159f, std::clamp(dv * nv - 0.5f, 0.0f, 1.0f));
        } break;
        case Marble: { // vetas: un seno deformado por ruido fractal
            float f = 2.0f + 3.0f * rnd(seed, 5);
            Vec3 q = p * f + Vec3(rnd(seed, 6), rnd(seed, 7), rnd(seed, 8)) * 10.0f;
            float turb = fbm(q, w * f);
            float stripe = 0.5f + 0.5f * std::sin(p.x * f * 3.0f + turb * 6.0f);
            float sharpness = std::clamp(1.0f - w * f * 2.0f, 0.0f, 1.0f); // vetas finas sólo de cerca
            m = lerpf(0.5f, stripe * stripe, sharpness);
        } break;
        case GasGiant: { // bandas suaves, retorcidas por turbulencia
            Vec3 q = p * 3.0f + Vec3(rnd(seed, 6), 0, rnd(seed, 7)) * 10.0f;
            float turb = fbm(q, w * 3.0f);
            float bands = 0.5f + 0.5f * std::sin((v + 0.12f * (turb - 0.5f)) * 3.14159f * (5.0f + 4.0f * rnd(seed, 5)));
            float sharp = std::clamp(1.0f - w * 4.0f, 0.0f, 1.0f);
            m = lerpf(0.5f, bands, sharp);
        } break;
        default: break;
    }

    albedo = lerp(c1, c2, m);
    // Esferas espejo: el patrón alterna cromo (color 1) y pintura (color 2).
    if (reflectivity > 0.5f) reflectivity = lerpf(reflectivity, 0.08f, m);
}

} // namespace tex
