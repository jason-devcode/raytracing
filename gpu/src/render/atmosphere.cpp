#include "atmosphere.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kGround = 6360.0f, kTop = 6460.0f; // km
const Vec3 kRayleigh(5.802e-3f, 13.558e-3f, 33.1e-3f); // por km, a nivel del mar
constexpr float kMie = 6.0e-3f, kMieAbsorb = 0.7e-3f;  // un día claro con algo de bruma
const Vec3 kOzone(0.650e-3f, 1.881e-3f, 0.085e-3f);
constexpr float kMieG = 0.78f;
constexpr int kTransW = 256, kTransH = 64, kMultiN = 32;

Vec3 mul(const Vec3& a, const Vec3& b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
Vec3 expNeg(const Vec3& a) { return {std::exp(-a.x), std::exp(-a.y), std::exp(-a.z)}; }
float luma(const Vec3& c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }
float smooth(float a, float b, float v) {
    const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f); // vale también con a > b
    return t * t * (3 - 2 * t);
}

struct Medium {
    Vec3 rayleigh, extinction;
    float mie;
};
Medium medium(float h) {
    h = std::max(h, 0.0f);
    const float r = std::exp(-h / 8.0f), m = std::exp(-h / 1.2f), o = std::max(0.0f, 1.0f - std::fabs(h - 25.0f) / 15.0f);
    Medium d;
    d.rayleigh = kRayleigh * r;
    d.mie = kMie * m;
    const float e = (kMie + kMieAbsorb) * m;
    d.extinction = d.rayleigh + Vec3(e, e, e) + kOzone * o;
    return d;
}

float exitDistance(float r, float mu, float radius) { return -r * mu + std::sqrt(std::max(r * r * (mu * mu - 1) + radius * radius, 0.0f)); }
bool hitsGround(float r, float mu) { return mu < 0 && r * r * (mu * mu - 1) + kGround * kGround >= 0; }

template <class T> T bilinear(const std::vector<T>& t, int w, int h, float u, float v) {
    u = std::clamp(u, 0.0f, 1.0f) * float(w - 1);
    v = std::clamp(v, 0.0f, 1.0f) * float(h - 1);
    const int x = std::min(int(u), w - 2), y = std::min(int(v), h - 2);
    const float a = u - float(x), b = v - float(y);
    const T* p = &t[size_t(y) * size_t(w) + size_t(x)];
    return (p[0] * (1 - a) + p[1] * a) * (1 - b) + (p[w] * (1 - a) + p[w + 1] * a) * b;
}

} // namespace

// Coordenadas de Bruneton: reparten la tabla por la distancia hasta salir de la atmósfera.
Vec3 Atmosphere::transmittance(float height, float mu) const {
    const float r = kGround + std::clamp(height, 0.0f, kTop - kGround);
    if (hitsGround(r, mu)) return {0, 0, 0};
    const float H = std::sqrt(kTop * kTop - kGround * kGround), rho = std::sqrt(std::max(r * r - kGround * kGround, 0.0f));
    const float d = exitDistance(r, mu, kTop), lo = kTop - r, hi = rho + H;
    return bilinear(transLut, kTransW, kTransH, (d - lo) / (hi - lo), rho / H);
}

Vec3 Atmosphere::multiple(float height, float cosSun) const {
    return bilinear(multiLut, kMultiN, kMultiN, cosSun * 0.5f + 0.5f, height / (kTop - kGround));
}

void Atmosphere::init() {
    transLut.resize(size_t(kTransW) * kTransH);
    const float H = std::sqrt(kTop * kTop - kGround * kGround);
    for (int y = 0; y < kTransH; ++y)
        for (int x = 0; x < kTransW; ++x) {
            const float rho = H * float(y) / float(kTransH - 1), r = std::sqrt(rho * rho + kGround * kGround);
            const float lo = kTop - r, hi = rho + H, d = lo + (hi - lo) * float(x) / float(kTransW - 1);
            const float mu = d == 0 ? 1.0f : std::clamp((H * H - rho * rho - d * d) / (2 * r * d), -1.0f, 1.0f);
            Vec3 depth(0, 0, 0);
            const int n = 200;
            for (int i = 0; i < n; ++i) {
                const float t = d * (float(i) + 0.5f) / float(n);
                depth += medium(std::sqrt(r * r + t * t + 2 * r * mu * t) - kGround).extinction * (d / float(n));
            }
            transLut[size_t(y) * kTransW + size_t(x)] = expNeg(depth);
        }
    // Rebotes de segundo orden en adelante: la luz que llega a un punto desde todas direcciones tras un
    // rebote, y la fracción que vuelve a rebotar, que se suma como una serie geométrica.
    multiLut.resize(size_t(kMultiN) * kMultiN);
#pragma omp parallel for schedule(dynamic)
    for (int y = 0; y < kMultiN; ++y)
        for (int x = 0; x < kMultiN; ++x) {
            const float h = 0.01f + (kTop - kGround - 0.02f) * float(y) / float(kMultiN - 1), cs = 2.0f * float(x) / float(kMultiN - 1) - 1;
            const float r = kGround + h, ss = std::sqrt(std::max(1 - cs * cs, 0.0f));
            Vec3 light(0, 0, 0), again(0, 0, 0);
            const int N = 8;
            for (int i = 0; i < N; ++i)
                for (int j = 0; j < N; ++j) {
                    const float mu = 1 - 2 * (float(i) + 0.5f) / N, phi = 2 * kPi * (float(j) + 0.5f) / N, s = std::sqrt(1 - mu * mu);
                    const bool ground = hitsGround(r, mu);
                    const float d = ground ? -r * mu - std::sqrt(std::max(r * r * (mu * mu - 1) + kGround * kGround, 0.0f)) : exitDistance(r, mu, kTop);
                    Vec3 T(1, 1, 1);
                    const int n = 20;
                    for (int k = 0; k < n; ++k) {
                        const float dt = d / n, t = dt * (float(k) + 0.5f), rr = std::sqrt(r * r + t * t + 2 * r * mu * t);
                        const Medium m = medium(rr - kGround);
                        const Vec3 st = expNeg(m.extinction * dt), scatter = m.rayleigh + Vec3(m.mie, m.mie, m.mie);
                        const Vec3 part((1 - st.x) / m.extinction.x, (1 - st.y) / m.extinction.y, (1 - st.z) / m.extinction.z);
                        const float up = (r * cs + t * (mu * cs + s * std::cos(phi) * ss)) / rr;
                        const Vec3 w = mul(T, mul(scatter, part)) * (1 / (4 * kPi));
                        light += mul(w, transmittance(rr - kGround, up));
                        again += w * (4 * kPi);
                        T = mul(T, st);
                    }
                    if (ground) {
                        const float up = (r * cs + d * (mu * cs + s * std::cos(phi) * ss)) / kGround;
                        light += mul(T, transmittance(0, up)) * (std::max(up, 0.0f) * 0.25f / kPi);
                    }
                }
            light = light * (1.0f / (N * N));
            again = again * (1.0f / (N * N));
            multiLut[size_t(y) * kMultiN + size_t(x)] = {light.x / (1 - again.x), light.y / (1 - again.y), light.z / (1 - again.z)};
        }
}

Vec3 Atmosphere::radiance(float h, float mu, float azimuth, float cs, int steps) const {
    const float r = kGround + h, s = std::sqrt(std::max(1 - mu * mu, 0.0f)), ss = std::sqrt(std::max(1 - cs * cs, 0.0f));
    const float g = mu * cs + s * ss * std::cos(azimuth); // coseno del ángulo con el sol
    const float phaseR = 3.0f / (16 * kPi) * (1 + g * g), g2 = kMieG * kMieG;
    const float phaseM = 3.0f / (8 * kPi) * (1 - g2) * (1 + g * g) / ((2 + g2) * std::pow(1 + g2 - 2 * kMieG * g, 1.5f));
    const float d = exitDistance(r, mu, kTop);
    Vec3 L(0, 0, 0), T(1, 1, 1);
    float t0 = 0;
    for (int k = 0; k < steps; ++k) { // pasos cada vez más largos: cerca del suelo hay mucho más aire
        const float a = float(k + 1) / float(steps), t1 = d * a * a, dt = t1 - t0, t = t0 + 0.5f * dt;
        t0 = t1;
        const float rr = std::sqrt(r * r + t * t + 2 * r * mu * t), hh = rr - kGround;
        const Medium m = medium(hh);
        const float up = (r * cs + t * g) / rr;
        const Vec3 st = expNeg(m.extinction * dt);
        const Vec3 part((1 - st.x) / m.extinction.x, (1 - st.y) / m.extinction.y, (1 - st.z) / m.extinction.z);
        const Vec3 direct = mul(m.rayleigh * phaseR + Vec3(m.mie, m.mie, m.mie) * phaseM, transmittance(hh, up));
        const Vec3 rest = mul(m.rayleigh + Vec3(m.mie, m.mie, m.mie), multiple(hh, up));
        L += mul(T, mul(direct + rest, part));
        T = mul(T, st);
    }
    return L;
}

// Un sitio a 40 grados de latitud, en primavera. El jardín del estudio mira al oeste, así que el sol se pone
// por ahí. En los ejes del motor, el sur queda hacia +z.
static Vec3 skyPosition(float hourAngle, float declination) {
    const float lat = 40.0f * kPi / 180;
    const float up = std::sin(lat) * std::sin(declination) + std::cos(lat) * std::cos(declination) * std::cos(hourAngle);
    const float west = std::cos(declination) * std::sin(hourAngle);
    const float south = std::sin(lat) * std::cos(declination) * std::cos(hourAngle) - std::cos(lat) * std::sin(declination);
    const Vec3 W(-0.975f, 0, 0.222f), SOUTH(0.222f, 0, 0.975f);
    return normalize(W * west + SOUTH * south + Vec3(0, up, 0));
}
Vec3 Atmosphere::sunAt(float hour) { return skyPosition((hour - 13.0f) / 24 * 2 * kPi, 10.0f * kPi / 180); } // el mediodía del sol, a la una
Vec3 Atmosphere::moonAt(float hour) { return skyPosition((hour - 13.0f) / 24 * 2 * kPi - kPi + 0.75f, -6.0f * kPi / 180); } // creciente, casi llena

void Atmosphere::compute(const Vec3& sunDir, const Vec3& moonDir, State& out) const {
    out.sunDir = sunDir;
    out.moonDir = moonDir;
    // La escala: que con el sol a 59 grados su luz valga 2.
    const Vec3 high = transmittance(0.05f, 0.857f);
    const float scale = 2.0f / luma(high); // irradiancia / pi
    const float height = 0.05f, cs = sunDir.y;
    // El disco del sol mide medio grado: cruza el horizonte poco a poco.
    const float el = std::asin(std::clamp(cs, -1.0f, 1.0f)) * 180 / kPi;
    out.sun = transmittance(height, std::max(cs, 0.004f)) * (scale * smooth(-0.7f, 0.5f, el));
    out.cloudSun = transmittance(3.0f, std::max(cs, -0.028f)) * (scale * smooth(-3.2f, -1.4f, el));
    out.sky.resize(size_t(kWidth) * kHeight * 4);
    const float E = scale * kPi;
#pragma omp parallel for schedule(static)
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x) {
            const float v = float(y) / float(kHeight - 1), up = std::sin(std::max(v * v * 0.5f * kPi, 0.0015f));
            const Vec3 c = radiance(height, up, kPi * float(x) / float(kWidth - 1), cs, 36) * E;
            float* p = &out.sky[4 * (size_t(y) * kWidth + size_t(x))];
            p[0] = c.x;
            p[1] = c.y;
            p[2] = c.z;
            p[3] = 1;
        }
    // La media sobre la bóveda, pesada por el coseno (lo que recibe un suelo horizontal), y el horizonte.
    Vec3 sum(0, 0, 0), low(0, 0, 0);
    float weight = 0;
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x) {
            const float v = float(y) / float(kHeight - 1), a = v * v * 0.5f * kPi, w = std::sin(a) * std::cos(a) * v;
            const float* p = &out.sky[4 * (size_t(y) * kWidth + size_t(x))];
            sum += Vec3(p[0], p[1], p[2]) * w;
            weight += w;
            if (y >= 6 && y < 26 && x < 24) low += Vec3(p[0], p[1], p[2]) * (1.0f / (20 * 24));
        }
    out.ambient = sum / weight;
    out.horizon = low;

    // Entre el mediodía y el crepúsculo la luz baja miles de veces, y ni el ojo ni una cámara enseñan eso: se
    // adaptan. Aquí la adaptación va en la propia luz (casi todo lo que se pierde se devuelve), y así las
    // lámparas y la exposición de cada escenario siguen valiendo a cualquier hora.
    const auto lit = [&](const Vec3& sky, const Vec3& sun, float s) { return luma(sky) + 0.4f * luma(sun) * std::max(s, 0.0f); };
    const float now = std::max(lit(out.ambient, out.sun, cs), 1e-6f), noon = 1.0f;
    const float adapt = std::min(std::pow(std::max(noon / now, 1.0f), 0.45f + 0.16f * smooth(0.0f, -6.0f, el)), 260.0f);
    out.sun = out.sun * adapt;
    out.cloudSun = out.cloudSun * adapt;
    out.ambient = out.ambient * adapt;
    out.horizon = out.horizon * adapt;
    for (size_t i = 0; i < out.sky.size(); ++i)
        if (i % 4 != 3) out.sky[i] *= adapt;

    out.night = 1.0f - smooth(-11.0f, -4.0f, el);
    // La luna: su fase es el ángulo que forma con el sol. Su luz, la del sol rebotada en roca gris: blanca, pero
    // de noche el ojo la ve azulada.
    out.moonPhase = 0.5f * (1 - dot(sunDir, moonDir));
    const float moonEl = std::asin(std::clamp(moonDir.y, -1.0f, 1.0f)) * 180 / kPi;
    const Vec3 t = transmittance(height, std::max(moonDir.y, 0.004f)) / luma(high);
    out.moon = mul(t, Vec3(0.105f, 0.125f, 0.185f)) * (smooth(-0.7f, 6.0f, moonEl) * out.moonPhase * out.moonPhase * out.night);
}
