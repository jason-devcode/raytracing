#include "city_lights.h"

#include <algorithm>
#include <cmath>
#include <cstring>

Vec3 citylights::write(const std::vector<PointLight>& lights, const Vec3& cam, float power, EmitterGPU* emitters, uint32_t* out) {
    const Vec3 corner((std::floor(cam.x / kCell) - kN / 2) * kCell, 0, (std::floor(cam.z / kCell) - kN / 2) * kCell);
    struct Cell {
        int count = 0;
        float weight[kPerCell];
        uint32_t lamp[kPerCell];
    };
    static thread_local std::vector<Cell> cells;
    cells.assign(size_t(kN) * kN, Cell{});
    int n = 0;
    for (const PointLight& l : lights) {
        if (n >= kMaxLamps) break;
        const bool beam = dot(l.dir, l.dir) > 0;
        const float r = l.bulbRadius, bright = dot(l.color, Vec3(0.2126f, 0.7152f, 0.0722f)) * power, reach = beam ? 40.0f : 14.0f + 5.0f * std::sqrt(bright);
        const int x0 = std::max(0, int((l.pos.x - reach - corner.x) / kCell)), x1 = std::min(kN - 1, int((l.pos.x + reach - corner.x) / kCell));
        const int z0 = std::max(0, int((l.pos.z - reach - corner.z) / kCell)), z1 = std::min(kN - 1, int((l.pos.z + reach - corner.z) / kCell));
        if (x0 > x1 || z0 > z1 || l.pos.x + reach < corner.x || l.pos.z + reach < corner.z) continue;
        const uint32_t id = uint32_t(n++);
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) {
                const Vec3 p(corner.x + (float(x) + 0.5f) * kCell, 0, corner.z + (float(z) + 0.5f) * kCell);
                const Vec3 v(p.x - l.pos.x, 0, p.z - l.pos.z);
                const float d2 = dot(v, v);
                if (d2 > (reach + 11) * (reach + 11) || (beam && dot(v, l.dir) < -11)) continue;
                const float w = bright / (d2 + 60.0f);
                Cell& c = cells[size_t(z) * kN + size_t(x)];
                int at = c.count;
                while (at > 0 && c.weight[at - 1] < w) --at;
                if (at >= kPerCell) continue;
                c.count = std::min(c.count + 1, kPerCell);
                for (int k = c.count - 1; k > at; --k) {
                    c.weight[k] = c.weight[k - 1];
                    c.lamp[k] = c.lamp[k - 1];
                }
                c.weight[at] = w;
                c.lamp[at] = id;
            }
        EmitterGPU e;
        const Vec3 axis = beam ? normalize(cross(l.dir, Vec3(0, 1, 0))) : Vec3(1, 0, 0), half = axis * ((beam ? 5.0f : 0.7853982f) * r);
        const Vec3 radiance = l.color * (power / (r * r * (beam ? 6.4f : 1.0f)));
        put(e.a, l.pos - half, r);
        put(e.b, l.pos + half, beam ? 1.0f : 2.0f);
        put(e.color, radiance, 2 * r * 2 * length(half) * dot(radiance, Vec3(0.2126f, 0.7152f, 0.0722f)));
        put(e.dir, l.dir, dot(half, half));
        emitters[id] = e;
    }
    for (size_t k = 0; k < cells.size(); ++k) {
        uint32_t* w = out + k * (1 + kPerCell);
        w[0] = uint32_t(cells[k].count);
        std::memcpy(w + 1, cells[k].lamp, size_t(cells[k].count) * 4);
    }
    return corner;
}
