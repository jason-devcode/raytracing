#include "grass_field.h"
#include "mesh_library.h"

#include <algorithm>
#include <cmath>

namespace {

// Pasto de verdad alrededor de la cámara: parches de briznas en dos anillos, de 1 m hasta
// 40 m y de 2 m hasta 130 m. Cada parche sigue la pendiente con un plano (una cizalla: la
// altura sube con la pendiente y las briznas siguen verticales); el error de ese plano crece
// con el cuadrado del tamaño del parche, así que los parches son pequeños: con los de 3 y 9 m
// que había antes se veían escalones y zonas cuadradas. Al final del anillo exterior las
// briznas se acortan hasta fundirse con el suelo, que a esa distancia tiene el color medio
// del césped. Más allá, hasta el horizonte, el prado es esa textura.
struct Ring {
    float cell, r0, r1, height;
};
constexpr Ring kRings[2] = {{1.0f, 0.0f, 40.0f, 1.0f}, {2.0f, 40.0f, 130.0f, 1.15f}};

} // namespace

const GrassField::Cell& GrassField::cell(int ri, int ix, int iz) {
    Cell& c = cache[ri][size_t(iz & (kCacheSide - 1)) * kCacheSide + size_t(ix & (kCacheSide - 1))];
    if (c.ix != ix || c.iz != iz) {
        const float S = kRings[ri].cell;
        const float px = (float(ix) + 0.5f) * S, pz = (float(iz) + 0.5f) * S, e = 0.25f * S;
        c.ix = ix;
        c.iz = iz;
        c.h = height(px, pz);
        c.gx = (height(px + e, pz) - height(px - e, pz)) / (2.0f * e);
        c.gz = (height(px, pz + e) - height(px, pz - e)) / (2.0f * e);
        c.bare = bare(px, pz, S);
        c.seed = hashU(uint32_t(ix) * 73856093u ^ uint32_t(iz) * 19349663u ^ uint32_t(ri) * 83492791u);
    }
    return c;
}

void GrassField::build(const FrameInput& in, const MeshLibrary& meshes, InstanceBuilder& out) {
    const MeshGPU* const patches[3] = {meshes.find("hierba 0"), meshes.find("hierba 1"), meshes.find("hierba 2")};
    if (!patches[0]) return;
    const Camera& cam = in.camera;
    const Vec3 cp = cam.pos;
    // Recorte por el campo de visión (con margen): fuera de él, el pasto no se ve y apenas
    // influye en lo que se ve (sus sombras miden centímetros; los rayos de GI y los reflejos
    // que llegan hasta allí ven el suelo, que ya tiene el color del césped). Cerca de la
    // cámara (kAlwaysNear) se pone siempre: por las sombras y la luz rebotada de alrededor, y
    // porque las gotas y burbujas, al refractar, enseñan lo que hay detrás de la cámara.
    // Así hay la mitad de instancias: menos TLAS que construir y menos que recorrer.
    const float kAlwaysNear = 14.0f;
    const float margin = 0.2f; // radianes de más a cada lado
    const float tanX = std::tan(std::atan(cam.tanHalfFovY * cam.aspect) + margin);
    const float tanY = std::tan(std::atan(cam.tanHalfFovY) + margin);
    const float secX = std::sqrt(1.0f + tanX * tanX), secY = std::sqrt(1.0f + tanY * tanY);
    auto visible = [&](float px, float py, float pz, float radius) {
        const Vec3 d(px - cp.x, py - cp.y, pz - cp.z);
        const float x = dot(d, cam.right), y = dot(d, cam.up), z = dot(d, cam.forward);
        return std::fabs(x) - z * tanX <= radius * secX && std::fabs(y) - z * tanY <= radius * secY;
    };
    for (int ri = 0; ri < 2; ++ri) {
        const Ring& rg = kRings[ri];
        const float S = rg.cell;
        const int cx0 = int(std::floor(cp.x / S)), cz0 = int(std::floor(cp.z / S));
        const int R = int(rg.r1 / S) + 1;
        for (int iz = cz0 - R; iz <= cz0 + R; ++iz)
            for (int ix = cx0 - R; ix <= cx0 + R; ++ix) {
                const float px = (float(ix) + 0.5f) * S, pz = (float(iz) + 0.5f) * S;
                const float dx = px - cp.x, dz = pz - cp.z, d2 = dx * dx + dz * dz;
                if (d2 >= rg.r1 * rg.r1) continue; // casi una de cada cuatro: las esquinas
                const float d = std::sqrt(d2);
                // Cada anillo empieza un poco antes de donde acaba el anterior: si no, quedaban
                // arcos sin pasto en el borde (un parche grande con el centro justo antes de r0
                // se descartaba, y los pequeños del anillo interior no llegaban hasta él).
                if (d + 0.75f * S < rg.r0 || d >= rg.r1) continue;
                float k = rg.height;
                if (ri == 1) k *= std::clamp((rg.r1 - d) / 40.0f, 0.0f, 1.0f); // se desvanece al final
                if (k <= 0.02f) continue;
                const Cell& c = cell(ri, ix, iz);
                if (c.bare) continue;
                // La esfera que envuelve el parche: media diagonal de la celda, y el desnivel
                // de la pendiente en ella (las briznas miden poco más de 10 cm).
                const float slope = 0.5f * S * (std::fabs(c.gx) + std::fabs(c.gz));
                if (d > kAlwaysNear && !visible(px, c.h + 0.1f, pz, 0.71f * S + slope + 0.2f)) continue;
                // Giro de 0, 90, 180 o 270° y a veces en espejo: el parche cuadrado sigue
                // cubriendo su celda entera (con un giro cualquiera quedaban calvas en las
                // esquinas) y aun así hay 8 variantes para que no se note la repetición.
                static constexpr float kCos[4] = {1, 0, -1, 0}, kSin[4] = {0, 1, 0, -1};
                const float mirror = (c.seed & 4u) ? -1.0f : 1.0f;
                const float co = kCos[c.seed & 3u] * S, sn = kSin[c.seed & 3u] * S;
                const MeshGPU* gm = patches[(c.seed >> 3) % 3u];
                const float gmat[3][4] = {{co * mirror, 0, sn, px},
                                          {(c.gx * co - c.gz * sn) * mirror, k, c.gx * sn + c.gz * co, c.h - 0.01f * S},
                                          {-sn * mirror, 0, co, pz}};
                out.add(gmat, gmat, kKindMesh, Vec3(1, 1, 1), 0.0f, c.seed, 0.75f * S, kMatGrass, gm);
            }
    }
}
