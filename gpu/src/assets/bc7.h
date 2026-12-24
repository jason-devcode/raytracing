// Compresión de texturas a BC7 (en la CPU): bloques de 4x4 píxeles en 16 bytes, cuatro veces menos que
// RGBA8, que la GPU descomprime al leer. Sin ella, las escenas con objetos escaneados no caben en 6 GB.
#pragma once
#include "tga.h"

#include <string>

// Una textura comprimida con toda su cadena de mipmaps, del nivel 0 al de 1x1, seguidos.
struct Bc7Texture {
    uint32_t width = 0, height = 0, mips = 0;
    std::vector<uint8_t> data;
    static size_t levelBytes(uint32_t w, uint32_t h) { return size_t((w + 3) / 4) * ((h + 3) / 4) * 16; }
};

// srgb: los mipmaps se promedian en lineal, como debe ser con un color.
Bc7Texture compressBc7(const RgbaImage& img, bool srgb);

// Sólo el alfa de un nivel comprimido por compressBc7().
void decodeBc7Alpha(const uint8_t* blocks, uint32_t w, uint32_t h, std::vector<uint8_t>& alpha);

// Comprimir tarda; el resultado se guarda en ~/.cache/raytracer-dlss y la siguiente vez sólo se lee.
bool loadBc7Cache(const std::string& key, Bc7Texture& out);
void saveBc7Cache(const std::string& key, const Bc7Texture& t);
