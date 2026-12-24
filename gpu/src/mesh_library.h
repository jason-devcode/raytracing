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

#include <map>
#include <string>
#include <utility>
#include <vector>

struct MeshGPU {
    AccelStruct blas, glassBlas, cutoutBlas;
    Buffer vertices, indices, glassIndices, cutoutIndices;
    uint32_t firstTriangle = 0;      // primero los opacos...
    uint32_t firstCutoutTriangle = 0; // ... luego los recortados por alfa (el shader los acepta o no)
    uint32_t firstGlassTriangle = 0;  // ... y al final los de cristal
    Vec3 bmin, bmax;
};

class MeshLibrary {
public:
    void init(VkContext& vk);
    void destroy();
    // Sube la malla, construye sus BLAS y vuelve a subir los arrays globales. Devuelve su
    // índice, o -1. Los descriptores hay que volver a escribirlos después (writeDescriptors).
    int add(const Mesh& mesh, std::string& error);
    // Suelta las mallas (con sus materiales y texturas) añadidas después de las primeras n. Así sólo hay
    // en la tarjeta un escenario grande a la vez. También cambian los descriptores.
    void keepFirst(int n);
    // Los materiales, para retocarlos en vivo: 36 números cada uno, como "struct Material" del shader.
    int materialCount() const { return int(names.size()); }
    const std::string& materialName(int i) const { return names[size_t(i)]; }
    float* materialData(int i) { return allMaterials.data() + size_t(i) * 36; }
    void materialsChanged(); // tras cambiarlos, a la tarjeta
    int count() const { return int(meshes.size()); }
    const MeshGPU* get(int i) const { return i >= 0 && size_t(i) < meshes.size() ? &meshes[size_t(i)] : nullptr; }
    // Bindings 6..11 del set: normales, UVs, info de triángulos, materiales, todas las texturas
    // (un array de descriptores) y tangentes.
    void writeDescriptors(VkDescriptorSet set) const;

private:
    // Una textura en la GPU, cada una con su tamaño y su cadena de mipmaps.
    struct Texture {
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
    };
    void upload(); // arrays globales -> GPU
    // Sube una textura y devuelve su número (el índice en textures[] del shader). srgb: color
    // (la GPU pasa a lineal al leer); si no, datos tal cual (normales, rugosidad).
    int addTexture(const RgbaImage& img, bool srgb);
    // Igual, desde un PNG en memoria; los que ya estén subidos no se repiten. -1 si no hay nada.
    int addPng(const std::vector<uint8_t>& png, bool srgb, const std::string& what, std::string& error);

    VkContext* vk = nullptr;
    // Dónde acababan los arrays globales antes de añadir cada malla, para poder quitarla.
    struct Mark {
        size_t triangles, materials, textures;
    };
    std::vector<Mark> marks;
    static void destroyMesh(VkContext& vk, MeshGPU& g);
    void destroyTexture(Texture& t);
    std::vector<MeshGPU> meshes;
    // Por esquina: normal (xyz, 0) y UV. Por triángulo: material y base del nivel de mip.
    // Por material: ver "struct Material" del shader.
    std::vector<float> allNormals, allTangents, allUVs, allTriLod, allMaterials;
    std::vector<int32_t> allTriMat;
    std::vector<std::string> names; // de cada material
    std::vector<Texture> textures; // la 0 es blanca de 1x1 (rellena los huecos del array)
    std::map<std::pair<size_t, bool>, int> pngIndex; // hash del PNG y srgb -> número de textura
    Buffer cornerNormalBuf, cornerUVBuf, triInfoBuf, materialBuf, cornerTangentBuf;
    VkSampler sampler = VK_NULL_HANDLE;
};
