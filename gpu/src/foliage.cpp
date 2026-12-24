#include "foliage.h"
#include "instance_builder.h" // hash01

#include <algorithm>
#include <cmath>

namespace {

struct Builder {
    std::vector<Vec3> P;
    std::vector<uint32_t> I;
    std::vector<float> UV;
    uint32_t next; // semilla
    float rnd() { return hash01(next++); }
    float rnd(float a, float b) { return a + (b - a) * rnd(); }
    Vec3 dir() { // dirección al azar en la esfera
        const float z = rnd(-1, 1), a = rnd(0, 6.2831853f), r = std::sqrt(1 - z * z);
        return Vec3(r * std::cos(a), z, r * std::sin(a));
    }
    void tri(uint32_t a, uint32_t b, uint32_t c, float u, float va, float vb, float vc) {
        I.insert(I.end(), {a, b, c});
        UV.insert(UV.end(), {u, va, u, vb, u, vc});
    }
    // Una hoja: un rombo doblado por el nervio (los dos lados no miran igual, y no parece de papel).
    void leaf(const Vec3& at, const Vec3& along, float len, bool petal = false) {
        Vec3 side = cross(along, dir());
        if (length(side) < 1e-3f) return;
        side = normalize(side);
        const Vec3 up = cross(side, along);
        const float w = len * rnd(0.24f, 0.34f), u = rnd();
        const uint32_t i = uint32_t(P.size());
        P.push_back(at);
        P.push_back(at + along * (0.45f * len) + side * w + up * (0.12f * len));
        P.push_back(at + along * len);
        P.push_back(at + along * (0.45f * len) - side * w + up * (0.12f * len));
        const float v0 = petal ? 2.0f : 0.0f, vm = petal ? 2.0f : 0.45f, v1 = petal ? 2.0f : 1.0f;
        tri(i, i + 1, i + 2, u, v0, vm, v1);
        tri(i, i + 2, i + 3, u, v0, v1, vm);
    }
    // Tramo de rama: un cono truncado.
    void limb(const Vec3& a, const Vec3& b, float ra, float rb, int sides) {
        const Vec3 d = normalize(b - a);
        const Vec3 x = normalize(cross(d, std::fabs(d.y) < 0.9f ? Vec3(0, 1, 0) : Vec3(1, 0, 0))), y = cross(d, x);
        const uint32_t i0 = uint32_t(P.size());
        for (int s = 0; s < sides; ++s) {
            const float t = 6.2831853f * float(s) / float(sides);
            const Vec3 o = x * std::cos(t) + y * std::sin(t);
            P.push_back(a + o * ra);
            P.push_back(b + o * rb);
        }
        for (int s = 0; s < sides; ++s) {
            const uint32_t p = i0 + 2 * uint32_t(s), q = i0 + 2 * uint32_t((s + 1) % sides);
            tri(p, q, q + 1, 0.5f, -1, -1, -1);
            tri(p, q + 1, p + 1, 0.5f, -1, -1, -1);
        }
    }
    // Una rama con sus ramas: avanza a tramos que se tuercen un poco y suben buscando la luz.
    void branch(Vec3 at, Vec3 d, float len, float radius, int level) {
        const int pieces = level == 0 ? 7 : level == 1 ? 4 : 2;
        const float step = len / float(pieces);
        for (int k = 0; k < pieces; ++k) {
            const float t0 = float(k) / float(pieces), t1 = float(k + 1) / float(pieces);
            const Vec3 to = at + d * step;
            limb(at, to, radius * (1 - 0.75f * t0), radius * (1 - 0.75f * t1), level == 0 ? 10 : level == 1 ? 6 : 3);
            const int children = level == 0 ? (k < 2 ? 0 : 4) : level == 1 ? 3 : level == 2 ? 3 : 0;
            for (int c = 0; c < children; ++c) {
                const Vec3 from = at + (to - at) * rnd();
                const float spread = level == 0 ? rnd(0.9f, 1.5f) : rnd(0.6f, 1.2f);
                Vec3 side = dir();
                side = side - d * dot(side, d);
                if (length(side) < 0.1f) continue;
                const Vec3 nd = normalize(d + normalize(side) * spread + Vec3(0, 0.15f, 0));
                // Las ramas del tronco, más cortas arriba: la copa queda redondeada.
                const float l = level == 0 ? 3.4f * std::sqrt(std::max(0.05f, 1.15f - t0)) * rnd(0.75f, 1.1f)
                                           : len * rnd(0.40f, 0.60f);
                branch(from, nd, l, radius * (level == 0 ? 0.36f : 0.45f), level + 1);
            }
            if (level >= 2)
                for (int c = 0; c < (level == 3 ? 6 : 4); ++c)
                    leaf(at + (to - at) * rnd(), normalize(dir() + d * 0.7f + Vec3(0, -0.15f, 0)), rnd(0.13f, 0.22f));
            at = to;
            d = normalize(d + dir() * (level == 0 ? 0.10f : 0.22f) + Vec3(0, level == 0 ? 0.12f : 0.06f, 0));
        }
        if (level >= 2)
            for (int c = 0; c < 5; ++c) leaf(at, normalize(dir() * 0.7f + d), rnd(0.14f, 0.22f));
    }
    Mesh mesh() {
        Mesh m;
        m.setTriangles(std::move(P), std::move(I), std::move(UV));
        return m;
    }
};

} // namespace

Mesh makeTree(uint32_t seed) {
    Builder b;
    b.next = seed * 0x100000u + 17u;
    b.branch(Vec3(0, -0.3f, 0), normalize(Vec3(b.rnd(-0.06f, 0.06f), 1, b.rnd(-0.06f, 0.06f))), 8.6f, 0.20f, 0);
    return b.mesh();
}

Mesh makeBush(uint32_t seed, bool flowers) {
    Builder b;
    b.next = seed * 0x100000u + 0x40000017u;
    // Las hojas llenan una cáscara gruesa con bultos: dentro no se ve nada, y no hace falta ponerlas.
    Vec3 lumps[9];
    for (Vec3& l : lumps) l = b.dir();
    for (int k = 0; k < 5200; ++k) {
        Vec3 d = b.dir();
        d.y = std::fabs(d.y);
        float r = 0.72f;
        for (const Vec3& l : lumps) r = std::max(r, 0.72f + 0.28f * std::pow(std::max(dot(d, l), 0.0f), 6.0f));
        r *= 1.0f - 0.45f * b.rnd() * b.rnd();
        const Vec3 at(d.x * r, d.y * r * 0.85f, d.z * r);
        const bool petal = flowers && d.y > 0.1f && b.rnd() < 0.20f;
        b.leaf(petal ? at * 1.03f : at, normalize(b.dir() + d * 0.9f), petal ? b.rnd(0.06f, 0.09f) : b.rnd(0.07f, 0.13f), petal);
    }
    return b.mesh();
}

Mesh makeTuft(uint32_t seed) {
    Builder b;
    b.next = seed * 0x100000u + 0x50000017u;
    for (int k = 0; k < 420; ++k) {
        // Cada hoja sale casi vertical y se vence hacia fuera, más cuanto más larga.
        const bool plume = k % 7 == 0;
        const float a = b.rnd(0, 6.2831853f), u = b.rnd(), lean = plume ? b.rnd(0.10f, 0.45f) : b.rnd(0.15f, 0.95f);
        const float len = plume ? b.rnd(0.95f, 1.2f) : b.rnd(0.55f, 1.0f), w = plume ? 0.004f : b.rnd(0.005f, 0.010f);
        const Vec3 outward(std::cos(a), 0, std::sin(a)), side(-std::sin(a), 0, std::cos(a));
        Vec3 at = outward * b.rnd(0, 0.10f) + side * b.rnd(-0.05f, 0.05f);
        const int n = 5;
        uint32_t last = 0;
        for (int s = 0; s <= n; ++s) {
            const float t = float(s) / float(n), hw = w * (plume ? 1.0f : 1.0f - 0.9f * t);
            const uint32_t i = uint32_t(b.P.size());
            b.P.push_back(at - side * hw);
            b.P.push_back(at + side * hw);
            if (s) {
                const float v0 = float(s - 1) / float(n);
                b.tri(last, last + 1, i + 1, u, v0, v0, t);
                b.tri(last, i + 1, i, u, v0, t, t);
            }
            last = i;
            const float tilt = lean * (0.35f + 1.9f * t * t);
            at = at + (outward * std::sin(tilt) + Vec3(0, std::cos(tilt), 0)) * (len / float(n));
        }
        // La espiga: pelos cortos alrededor del último tramo.
        for (int h = 0; plume && h < 26; ++h) {
            const Vec3 from = at - (outward * 0.35f + Vec3(0, 0.9f, 0)) * b.rnd(0, 0.24f);
            const Vec3 d = normalize(b.dir() + Vec3(0, 1.2f, 0) + outward * 0.4f), s2 = normalize(cross(d, b.dir())) * 0.004f;
            const uint32_t i = uint32_t(b.P.size());
            b.P.push_back(from - s2);
            b.P.push_back(from + s2);
            b.P.push_back(from + d * b.rnd(0.04f, 0.07f));
            b.tri(i, i + 1, i + 2, u, 3, 3, 3);
        }
    }
    return b.mesh();
}

Mesh makeRock(uint32_t seed) {
    Builder b;
    b.next = seed * 0x100000u + 0x60000017u;
    // Una esfera cortada por planos al azar (las caras de la roca), con algo de relieve.
    Vec3 cut[14];
    float depth[14];
    for (int i = 0; i < 14; ++i) cut[i] = b.dir(), depth[i] = b.rnd(0.62f, 0.9f);
    const int U = 72, V = 36;
    for (int j = 0; j <= V; ++j)
        for (int i = 0; i < U; ++i) {
            const float t = 3.14159265f * float(j) / float(V), p = 6.2831853f * float(i) / float(U);
            const Vec3 d(std::sin(t) * std::cos(p), std::cos(t), std::sin(t) * std::sin(p));
            float r = 1.0f;
            for (int c = 0; c < 14; ++c) {
                const float k = dot(d, cut[c]);
                if (k > 0.05f) r = std::min(r, depth[c] / k);
            }
            r += 0.02f * std::sin(9.0f * d.x + 4.0f * d.y) * std::sin(11.0f * d.z + 3.0f * d.y);
            b.P.push_back(d * r);
        }
    for (int j = 0; j < V; ++j)
        for (int i = 0; i < U; ++i) {
            const uint32_t a = uint32_t(j * U + i), c = uint32_t(j * U + (i + 1) % U);
            b.tri(a, c, c + uint32_t(U), 0, 0, 0, 0);
            b.tri(a, c + uint32_t(U), a + uint32_t(U), 0, 0, 0, 0);
        }
    return b.mesh();
}
