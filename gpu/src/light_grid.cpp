#include "light_grid.h"

#include <algorithm>
#include <cmath>

namespace lightgrid {

// Formato: (inicio, cantidad) de cada celda y después los índices. Primero se cuenta cuántas
// luces tocan cada celda, luego dónde empieza cada lista y por último se rellenan.
void write(const std::vector<PointLight>& lights, int count, uint32_t* grid) {
    const size_t header = size_t(kN) * kN * 2;
    std::vector<uint32_t> perCell(size_t(kN) * kN, 0);
    auto forCells = [&](const PointLight& L, auto&& fn) {
        const int x0 = std::max(0, int(std::floor((L.pos.x - L.range - kOrigin) / kCell)));
        const int x1 = std::min(kN - 1, int(std::floor((L.pos.x + L.range - kOrigin) / kCell)));
        const int z0 = std::max(0, int(std::floor((L.pos.z - L.range - kOrigin) / kCell)));
        const int z1 = std::min(kN - 1, int(std::floor((L.pos.z + L.range - kOrigin) / kCell)));
        for (int cz = z0; cz <= z1; ++cz)
            for (int cx = x0; cx <= x1; ++cx) {
                // ¿El círculo del alcance toca la celda? (punto de la celda más cercano a la luz)
                const float minX = kOrigin + float(cx) * kCell, minZ = kOrigin + float(cz) * kCell;
                const float dx = std::max({minX - L.pos.x, 0.0f, L.pos.x - (minX + kCell)});
                const float dz = std::max({minZ - L.pos.z, 0.0f, L.pos.z - (minZ + kCell)});
                if (dx * dx + dz * dz <= L.range * L.range) fn(size_t(cz) * kN + size_t(cx));
            }
    };
    for (int i = 0; i < count; ++i) forCells(lights[size_t(i)], [&](size_t c) { ++perCell[c]; });
    std::vector<uint32_t> first(perCell.size()), used(perCell.size(), 0); // aparte: de `grid` no se lee (es memoria de la tarjeta)
    uint32_t next = uint32_t(header);
    for (size_t c = 0; c < perCell.size(); ++c) {
        const uint32_t n = std::min<uint32_t>(perCell[c], uint32_t(header + kMaxEntries) - next);
        first[c] = next;
        perCell[c] = n; // capacidad de la celda
        next += n;
    }
    for (int i = 0; i < count; ++i)
        forCells(lights[size_t(i)], [&](size_t c) {
            if (used[c] < perCell[c]) grid[first[c] + used[c]++] = uint32_t(i);
        });
    for (size_t c = 0; c < perCell.size(); ++c) {
        grid[2 * c] = first[c];
        grid[2 * c + 1] = used[c];
    }
}

} // namespace lightgrid
