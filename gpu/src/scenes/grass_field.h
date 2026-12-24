// Pasto de verdad alrededor de la cámara: instancias de parches de briznas que siguen el terreno.
// Lo usan el valle y el parque del pabellón, cada uno con su terreno y sus zonas sin pasto.
#pragma once
#include "frame_input.h"
#include "instances.h"

#include <cstdint>
#include <functional>
#include <vector>

class MeshLibrary;

class GrassField {
public:
    // height(x, z): altura del terreno. bare(x, z, lado): ¿se queda sin pasto la celda centrada ahí?
    GrassField(std::function<float(float, float)> height, std::function<bool(float, float, float)> bare)
        : height(std::move(height)), bare(std::move(bare)) {}
    void build(const FrameInput& in, const MeshLibrary& meshes, InstanceBuilder& out);

private:
    // Lo que no depende de la cámara (altura, pendiente y semilla de cada celda) se calcula una
    // vez y se guarda: antes eran 5 evaluaciones del terreno por parche y fotograma (unas 50 000,
    // ~1.5 ms de CPU). Una tabla por anillo, indexada por la celda módulo su tamaño: cubre de
    // sobra el anillo (83 y 133 celdas de lado) y, al moverse la cámara, las celdas que salen
    // dejan su hueco a las que entran.
    struct Cell {
        int ix = INT32_MIN, iz = INT32_MIN;
        float h, gx, gz;
        uint32_t seed;
        bool bare;
    };
    static constexpr int kCacheSide = 256;
    const Cell& cell(int ring, int ix, int iz);

    std::function<float(float, float)> height;
    std::function<bool(float, float, float)> bare;
    std::vector<Cell> cache[2] = {std::vector<Cell>(kCacheSide * kCacheSide), std::vector<Cell>(kCacheSide * kCacheSide)};
};
