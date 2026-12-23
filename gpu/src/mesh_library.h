// Las mallas de la escena en la GPU (la tetera, el coche, los parches de pasto, el cristal).
//
// Cada malla tiene su BLAS; sus normales, UVs y materiales van todos juntos en unos arrays
// globales (bindings 6-12 del shader), y cada instancia dice dónde empiezan sus triángulos
// (info.w). Los triángulos de cristal van aparte, en su propio BLAS y en una instancia con otra
// máscara: así los rayos de sombra y de oclusión ni los ven (la luz pasa) y todo lo demás sigue
// siendo opaco para el hardware (sin preguntar al shader en cada impacto).
#pragma once
#include "accel.h"
#include "mesh.h"
#include "tga.h"

#include <string>
#include <vector>

struct MeshGPU {
    AccelStruct blas, glassBlas;
    Buffer vertices, indices, glassIndices;
    uint32_t firstTriangle = 0;      // primero los opacos...
    uint32_t firstGlassTriangle = 0; // ... y luego los de cristal
    Vec3 bmin, bmax;
};

class MeshLibrary {
public:
    void init(VkContext& vk);
    void destroy();
    // Sube la malla, construye sus BLAS y vuelve a subir los arrays globales. Devuelve su
    // índice, o -1. Los descriptores hay que volver a escribirlos después (writeDescriptors).
    int add(const Mesh& mesh, std::string& error);
    const MeshGPU* get(int i) const { return i >= 0 && size_t(i) < meshes.size() ? &meshes[size_t(i)] : nullptr; }
    // Bindings 6..12 del set: normales, UVs, info de triángulos, materiales, texturas de color,
    // tangentes, mapas de normales.
    void writeDescriptors(VkDescriptorSet set) const;

private:
    // Un array de texturas en la GPU: todas las capas del mismo tamaño, con sus mipmaps.
    struct TexArray {
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
    };
    void upload(); // arrays globales + texturas -> GPU
    // srgb: color (la GPU pasa a lineal al leer). Si no, datos (mapas de normales) tal cual.
    void uploadTextureArray(const std::vector<RgbaImage>& images, bool srgb, TexArray& out);
    void destroyTextureArray(TexArray& t);

    VkContext* vk = nullptr;
    std::vector<MeshGPU> meshes;
    // Por esquina: normal (xyz, 0) y UV. Por triángulo: material y base del nivel de mip.
    // Por material: color difuso + capa de textura (-1 = sin textura), reflectividad, emisión,
    // mapa de normales y las transformaciones de UV de cada textura.
    std::vector<float> allNormals, allTangents, allUVs, allTriLod, allMaterials;
    std::vector<int32_t> allTriMat;
    std::vector<RgbaImage> textures, normalMaps;
    Buffer cornerNormalBuf, cornerUVBuf, triInfoBuf, materialBuf, cornerTangentBuf;
    TexArray colorTex, normalTex;
    VkSampler sampler = VK_NULL_HANDLE;
};
