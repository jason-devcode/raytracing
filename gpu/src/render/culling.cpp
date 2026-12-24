#include "culling.h"
#include "simd.h"

#include <algorithm>
#include <cmath>

ViewCone::ViewCone(const Camera& c) : pos(c.pos), dir(c.forward) {
    const float t = c.tanHalfFovY * std::sqrt(1 + c.aspect * c.aspect);
    cosine = 1 / std::sqrt(1 + t * t);
    sine = t * cosine;
}

bool ViewCone::sees(const Vec3& p, float r) const {
    const Vec3 v = p - pos;
    const float along = dot(v, dir), side = std::sqrt(std::max(dot(v, v) - along * along, 0.0f));
    return cosine * side - sine * along < r;
}

void cull(const float* x, const float* y, const float* z, const float* radius, size_t n, const CullRule& rule, uint64_t* keep) {
    using namespace simd;
    const ViewCone& c = rule.view;
    const vfloat px = set1(c.pos.x), py = set1(c.pos.y), pz = set1(c.pos.z), dx = set1(c.dir.x), dy = set1(c.dir.y), dz = set1(c.dir.z);
    const vfloat sine = set1(c.sine), cosine = set1(c.cosine), zero = set1(0.0f), near2 = set1(rule.nearDistance * rule.nearDistance);
    // Los umbrales, ya al cuadrado: r / d > k  <=>  r² > k² d², sin raíces ni divisiones.
    const vfloat seen = set1(rule.seen * rule.seen), near = set1(rule.near * rule.near), far = set1(rule.far * rule.far);
    for (size_t word = 0; word < (n + 63) / 64; ++word) {
        uint64_t bits64 = 0;
        const size_t first = word * 64, last = std::min(first + 64, n);
        for (size_t i = first; i < last; i += size_t(W)) {
            const vfloat vx = load(x + i) - px, vy = load(y + i) - py, vz = load(z + i) - pz, r = load(radius + i);
            const vfloat d2 = fmadd(vx, vx, fmadd(vy, vy, vz * vz));
            vfloat limit = select(d2 < near2, near, far);
            if (rule.visible) {
                const vfloat along = fmadd(vx, dx, fmadd(vy, dy, vz * dz)), side = sqrt(max(d2 - along * along, zero));
                limit = select(cosine * side - sine * along < r, seen, limit);
            }
            bits64 |= uint64_t(bits(r * r >= limit * d2)) << (i - first);
        }
        if (last - first < 64) bits64 &= (1ull << (last - first)) - 1;
        keep[word] = bits64;
    }
}
