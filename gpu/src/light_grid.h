// Rejilla de luces: el plano xz de -40 a 40 en celdas de 4x4. Cada celda guarda la lista de
// luces cuyo alcance la toca, y cada punto sólo mira las de su celda (con 300 farolillos, unas
// 20 en vez de 307). Fuera de la rejilla no llega ninguna luz. Mismos valores en el shader
// (shaders/rt/bindings.glsl).
#pragma once
#include "frame_input.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace lightgrid {
inline constexpr int kN = 20;
inline constexpr float kCell = 4.0f, kOrigin = -40.0f;
inline constexpr size_t kMaxEntries = 65536;
// Tamaño del buffer en uint32: (inicio, cantidad) por celda y después las listas.
inline constexpr size_t kBufferWords = size_t(kN) * kN * 2 + kMaxEntries;

// Escribe la rejilla de las primeras `count` luces en dst (kBufferWords palabras).
void write(const std::vector<PointLight>& lights, int count, uint32_t* dst);
} // namespace lightgrid
