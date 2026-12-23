// El mar: una superficie y = H(x, z, t) hecha con varias ondas sinusoidales.
//
// Cada onda avanza en una dirección distinta, con su propia frecuencia, velocidad y fase.
// Como las frecuencias no guardan proporción entre sí, el patrón nunca se repite y parece
// caótico, aunque sea una simple suma de senos.
//
// Todas las funciones son plantillas: funcionan con float (un rayo) y con simd::vfloat
// (16 rayos a la vez), con exactamente las mismas operaciones.
#pragma once
#include "math.h"
#include "simd.h"

// Altura máxima de las olas (suma de amplitudes): el mar siempre está entre y = -kWaveAmp
// y y = +kWaveAmp. Eso permite acotar dónde puede chocar un rayo con él.
static constexpr float kWaveAmp = 0.345f;

struct Ocean {
    float time = 0.0f;
    float amp = 1.0f; // 0 = sin mar (suelo de tablero plano)
};

namespace ocean {

struct Wave {
    float dx, dz;  // dirección (normalizada)
    float k;       // frecuencia espacial (radianes por unidad)
    float amp;     // amplitud
    float speed;   // radianes por segundo
    float phase;
};

static constexpr Wave kWaves[] = {
    {0.80f, 0.60f, 0.55f, 0.160f, 1.1f, 0.0f},
    {-0.45f, 0.89f, 0.90f, 0.090f, 1.5f, 1.7f},
    {0.96f, -0.28f, 1.60f, 0.050f, 2.1f, 4.1f},
    {-0.70f, -0.71f, 2.70f, 0.030f, 2.9f, 2.3f},
    {0.20f, -0.98f, 4.30f, 0.015f, 3.7f, 5.9f},
};

// Pendiente máxima posible de la superficie: suma de amp*k. Ninguna ola puede inclinarse más.
// Sirve para avanzar por un rayo con pasos "seguros" que nunca se saltan el agua.
static constexpr float kMaxSlope = 0.160f * 0.55f + 0.090f * 0.90f + 0.050f * 1.60f + 0.030f * 2.70f + 0.015f * 4.30f;

// Utilidades para escribir el mismo código con float y con vfloat.
template <class F> inline F C(float c);
template <> inline float C<float>(float c) { return c; }
template <> inline simd::vfloat C<simd::vfloat>(float c) { return simd::set1(c); }
inline float gabs(float x) { return std::fabs(x); }
inline simd::vfloat gabs(simd::vfloat x) { return simd::abs(x); }
inline float gfloor(float x) { return std::floor(x); }
inline simd::vfloat gfloor(simd::vfloat x) { return simd::floor(x); }

// Seno rápido: reducimos x a una vuelta, aproximamos con una parábola y la corregimos.
// Error máximo ~0.001, unas 10 operaciones y sin tablas, así que se vectoriza sin más.
template <class F> inline F fastSin(F x) {
    F u = x * C<F>(0.15915494f);       // x / 2π: ahora una vuelta = 1
    u = u - gfloor(u + C<F>(0.5f));    // u en [-0.5, 0.5)
    F y = C<F>(8.0f) * u - C<F>(16.0f) * u * gabs(u); // parábola que imita sin(2πu)
    return C<F>(0.225f) * (y * gabs(y) - y) + y;      // corrección
}
template <class F> inline F fastCos(F x) { return fastSin(x + C<F>(1.5707963f)); }

// Ondas pequeñas que SÓLO cambian la normal (no la altura): dan textura al agua cercana
// sin encarecer la intersección. Es la idea del "normal mapping".
static constexpr Wave kDetailWaves[] = {
    {0.31f, 0.95f, 7.3f, 0.0060f, 4.9f, 0.7f},
    {-0.88f, 0.47f, 11.7f, 0.0035f, 6.3f, 3.3f},
    {0.62f, -0.78f, 17.9f, 0.0020f, 8.1f, 1.9f},
};

// Altura del mar en (x, z).
template <class F> inline F height(F x, F z, const Ocean& oc) {
    F h = C<F>(0.0f);
    for (const Wave& w : kWaves) {
        F arg = (x * C<F>(w.dx) + z * C<F>(w.dz)) * C<F>(w.k) + C<F>(w.speed * oc.time + w.phase);
        h = h + C<F>(w.amp * oc.amp) * fastSin(arg);
    }
    return h;
}

// Normal del mar en (x, z), a partir de la pendiente (derivadas de la suma de senos).
// filterWidth: anchura del ray cone. Las ondas más finas que la huella del píxel se
// atenúan (el mismo principio que el filtrado del tablero): a lo lejos el mar se ve liso
// en vez de llenarse de brillos que parpadean.
inline Vec3 normal(float x, float z, const Ocean& oc, float filterWidth) {
    float gx = 0.0f, gz = 0.0f;
    auto add = [&](const Wave& w) {
        float arg = (x * w.dx + z * w.dz) * w.k + w.speed * oc.time + w.phase;
        float fw = filterWidth * w.k;
        float slope = w.amp * oc.amp * w.k * fastCos(arg) / (1.0f + fw * fw);
        gx += slope * w.dx;
        gz += slope * w.dz;
    };
    for (const Wave& w : kWaves) add(w);
    for (const Wave& w : kDetailWaves) add(w);
    return normalize(Vec3(-gx, 1.0f, -gz));
}

} // namespace ocean
