// Lector mínimo de imágenes TGA (el formato de las texturas del coche): sin comprimir (tipo 2)
// o comprimidas con RLE (tipo 10), de 24 o 32 bits por píxel.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct RgbaImage {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> pixels; // RGBA8. La fila 0 es la de ABAJO, como la v = 0 de los .obj
};

bool loadTga(const std::string& path, RgbaImage& out, std::string& error);
