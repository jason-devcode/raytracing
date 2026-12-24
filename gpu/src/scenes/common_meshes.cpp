#include "common_meshes.h"
#include "instances.h"
#include "mesh_library.h"

#include <cmath>
#include <cstdio>

static void addProceduralMeshes(MeshLibrary& library) {
    // El parche de pasto del valle: un césped de 1500 briznas cortas en 1x1 m, cada una un
    // triángulo afilado (dos esquinas en la base y la punta) con altura, grosor, giro e
    // inclinación al azar. UV: v = 0 en la base y 1 en la punta (el shader la aclara arriba).
    // Tres parches distintos (otras briznas al azar), para que no se repita el mismo patrón.
    for (uint32_t variant = 0; variant < 3; ++variant) {
        std::vector<Vec3> P;
        std::vector<uint32_t> I;
        std::vector<float> UV;
        // Repartidas en una rejilla de 39x39 con un desplazamiento al azar dentro de cada celda
        // (no del todo al azar: eso deja grumos y calvas).
        constexpr uint32_t kGrid = 39;
        for (uint32_t b = 0; b < kGrid * kGrid; ++b) {
            const uint32_t k = 0x6000u + variant * 0x100000u + b * 8u;
            const float gx = (float(b % kGrid) + hash01(k)) / float(kGrid), gz = (float(b / kGrid) + hash01(k + 1)) / float(kGrid);
            const Vec3 base(gx - 0.5f, 0.0f, gz - 0.5f);
            const float yaw = hash01(k + 2) * 6.2831853f, w = 0.008f + 0.008f * hash01(k + 3);
            const float hgt = 0.06f + 0.06f * hash01(k + 4) + 0.02f * hash01(k + 5);  // césped: 6-14 cm
            const float leanA = hash01(k + 6) * 6.2831853f, lean = (0.10f + 0.25f * hash01(k + 7)) * hgt;
            const Vec3 side(std::cos(yaw) * w, 0.0f, std::sin(yaw) * w);
            const Vec3 tip = base + Vec3(std::cos(leanA) * lean, hgt, std::sin(leanA) * lean);
            const uint32_t i0 = uint32_t(P.size());
            P.push_back(base - side);
            P.push_back(base + side);
            P.push_back(tip);
            I.insert(I.end(), {i0, i0 + 1, i0 + 2});
            UV.insert(UV.end(), {0.0f, 0.0f, 1.0f, 0.0f, 0.5f, 1.0f});
        }
        Mesh patch;
        patch.setTriangles(std::move(P), std::move(I), std::move(UV));
        std::string err;
        library.add(patch, err, "hierba " + std::to_string(variant));
    }
    // Un cristal de cuarzo: prisma hexagonal de radio 1 (de y = -1 a 0.55) con punta piramidal
    // hasta y = 1, en el espacio [-1, 1] como la caja (se coloca con la misma transformación).
    // Caras planas: cada triángulo con su normal de cara, hacia fuera.
    {
        std::vector<Vec3> P;
        std::vector<uint32_t> I;
        auto tri = [&](Vec3 a, Vec3 b, Vec3 c) {
            const Vec3 n = cross(b - a, c - a), centroid = (a + b + c) * (1.0f / 3.0f);
            if (dot(n, centroid - Vec3(0, -0.1f, 0)) < 0.0f) std::swap(b, c); // que mire hacia fuera
            const uint32_t i0 = uint32_t(P.size());
            P.push_back(a);
            P.push_back(b);
            P.push_back(c);
            I.insert(I.end(), {i0, i0 + 1, i0 + 2});
        };
        const Vec3 apex(0, 1, 0), bottom(0, -1, 0);
        for (int i = 0; i < 6; ++i) {
            const float a0 = float(i) * 1.0471976f, a1 = float(i + 1) * 1.0471976f;
            const Vec3 b0(std::cos(a0), -1, std::sin(a0)), b1(std::cos(a1), -1, std::sin(a1));
            const Vec3 t0(std::cos(a0), 0.55f, std::sin(a0)), t1(std::cos(a1), 0.55f, std::sin(a1));
            tri(b0, b1, t1);
            tri(b0, t1, t0);
            tri(t0, t1, apex);
            tri(b0, b1, bottom);
        }
        Mesh crystal;
        crystal.setTriangles(std::move(P), std::move(I), {});
        std::string err;
        library.add(crystal, err, "cristal");
    }
}

void addCommonMeshes(MeshLibrary& library, const std::string& teapotFile, const std::string& centerFile, Mesh& teapot) {
    library.beginBatch();
    addProceduralMeshes(library); // las primeras: el tono de cada brizna sale del número de su triángulo
    std::string err;
    if (teapot.load(teapotFile, err)) {
        library.add(teapot, err, "tetera");
        std::printf("Malla: %zu triángulos (un único BLAS para todas las teteras)\n", teapot.triangleCount());
    } else {
        std::fprintf(stderr, "Aviso: %s (sigo sin teteras)\n", err.c_str());
    }
    err.clear();
    if (Mesh car; car.load(centerFile, err)) { // el coche del centro de la plataforma, con sus materiales y texturas
        library.add(car, err, "coche");
        if (!err.empty()) std::fprintf(stderr, "Aviso: %s", err.c_str());
        std::printf("Centro: %s (%zu triángulos, %zu materiales)\n", centerFile.c_str(), car.triangleCount(), car.materials().size());
    } else {
        std::fprintf(stderr, "Aviso: %s (en el centro, la tetera)\n", err.c_str());
    }
    library.endBatch();
}
