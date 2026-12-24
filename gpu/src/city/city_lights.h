// Las luces de la ciudad de noche: cientos de farolas, pero a cada sitio sólo llegan unas pocas. Una rejilla alrededor
// de la cámara apunta en cada celda las que más la iluminan, y el shader sólo mira esas (rt/city.glsl).
//
// Las farolas no se mueven: su reparto se guarda y sólo se rehace al cambiar de celda o de manzanas. En cada fotograma se parte de él y
// se añaden los faros de los coches.
#pragma once
#include "frame_input.h"
#include "gpu_types.h"

#include <vector>

class CityLights {
public:
    static constexpr int kN = 52, kPerCell = 9; // mismos valores en rt/city.glsl
    static constexpr float kCell = 16.0f;
    static constexpr size_t kBufferWords = size_t(kN) * kN * (1 + kPerCell);
    static constexpr int kMaxLamps = 3000;

    // Deja los emisores en emitters y la rejilla en grid (memoria de la tarjeta: sólo escribe). Devuelve la esquina de la rejilla.
    Vec3 write(const std::vector<PointLight>& lights, const Vec3& camera, float power, EmitterGPU* emitters, uint32_t* grid);

private:
    struct Cell {
        int count = 0;
        float weight[kPerCell]; // de la que más ilumina a la que menos
        uint32_t lamp[kPerCell];
    };
    struct Grid {
        std::vector<Cell> cells;
        std::vector<EmitterGPU> lamps;
    };
    static void add(Grid& g, const PointLight& l, const Vec3& corner, float power);
    Grid fixed, now;
    std::vector<PointLight> fixedLights; // con qué se hizo fixed
    Vec3 fixedCorner{1e30f, 0, 0};
    float fixedPower = -1;
};
