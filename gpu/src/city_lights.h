// Las luces de la ciudad de noche: cientos de farolas, pero a cada sitio sólo llegan unas pocas. Una rejilla alrededor
// de la cámara apunta en cada celda las que más la iluminan, y el shader sólo mira esas (rt/city.glsl).
#pragma once
#include "frame_input.h"
#include "gpu_types.h"

#include <vector>

namespace citylights {
inline constexpr int kN = 52, kPerCell = 9; // mismos valores en rt/city.glsl
inline constexpr float kCell = 16.0f;
inline constexpr size_t kBufferWords = size_t(kN) * kN * (1 + kPerCell);
inline constexpr int kMaxLamps = 3000;

// Deja los emisores en emitters y la rejilla en grid. Devuelve la esquina de la rejilla.
Vec3 write(const std::vector<PointLight>& lights, const Vec3& camera, float power, EmitterGPU* emitters, uint32_t* grid);
} // namespace citylights
