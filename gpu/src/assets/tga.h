// Lectura de texturas: TGA (lector propio mínimo: sin comprimir o RLE, de 24 o 32 bits por
// píxel) y PNG en memoria (con libpng; son las texturas metidas dentro de los .glb).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct RgbaImage {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> pixels; // RGBA8. La fila 0 es la de v = 0 (abajo en los .obj, arriba en glTF)
};

bool loadTga(const std::string& path, RgbaImage& out, std::string& error);
bool decodePng(const uint8_t* data, size_t size, RgbaImage& out, std::string& error);
