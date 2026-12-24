// Las mallas de la escena en la GPU (la tetera, el coche, los parches de pasto, el cristal).
//
// Cada malla tiene su BLAS; sus triángulos y materiales van en dos arrays globales
// (bindings 6 y 9 del shader), y cada instancia dice dónde empiezan sus triángulos
// (info.w). Los triángulos de cristal van aparte, en su propio BLAS y en una instancia con otra
// máscara: así los rayos de sombra y de oclusión ni los ven (la luz pasa) y todo lo demás sigue
// siendo opaco para el hardware (sin preguntar al shader en cada impacto).
#pragma once
#include "accel.h"
#include "bc7.h"
#include "gpu_types.h"
#include "mesh.h"
#include "opacity.h"
#include "tga.h"

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

struct MeshGPU {
    AccelStruct blas, glassBlas, cutoutBlas;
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
    // índice, o -1. Con el nombre se la encuentra después, y así la llaman los archivos de escena.
    // shared: los materiales no son los de la malla sino los de otra ya añadida, que usa esta lista.
    int add(const Mesh& mesh, std::string& error, const std::string& name = {}, const Mesh* shared = nullptr, int sharedMesh = -1);
    const MeshGPU* find(const std::string& name) const { return get(indexOf(name)); }
    int indexOf(const std::string& name) const {
        const auto it = byName.find(name);
        return it == byName.end() ? -1 : it->second;
    }
    const std::string& nameOf(int mesh) const { return meshNames[size_t(mesh)]; }
    // ¿Caben estos triángulos (y las texturas ya preparadas) ahora mismo? Una estimación, algo por encima.
    bool fits(size_t triangles, std::string& error) const;
    // Cambia cada vez que hay que volver a escribir los descriptores (writeDescriptors).
    uint32_t version() const { return changes; }
    int firstMaterial(int mesh) const { return int(marks[size_t(mesh)].materials); }
    // Suelta las mallas (con sus materiales y texturas) añadidas después de las primeras n. Así sólo hay
    // en la tarjeta un escenario grande a la vez.
    void keepFirst(int n);
    // Los materiales, para retocarlos en vivo: 36 números cada uno, como "struct Material" del shader.
    size_t preparedBytes() const; // lo que ocuparán las que dejó decodeTextures()
    int materialCount() const { return int(names.size()); }
    const std::string& materialName(int i) const { return names[size_t(i)]; }
    int findMaterial(const std::string& name) const { // la última con ese nombre, o -1
        for (int i = materialCount() - 1; i >= 0; --i)
            if (names[size_t(i)] == name) return i;
        return -1;
    }
    float* materialData(int i) { return allMaterials.data() + size_t(i) * 36; }
    void materialsChanged(); // tras cambiarlos, a la tarjeta
    int count() const { return int(meshes.size()); }
    const MeshGPU* get(int i) const { return i >= 0 && size_t(i) < meshes.size() ? &meshes[size_t(i)] : nullptr; }
    // Prepara las texturas de la malla en varios hilos (las comprime a BC7 o las saca de la caché, ver
    // bc7.h), para que add() sólo tenga que subirlas. No
    // toca la tarjeta: se puede llamar desde un hilo de carga. done / total: por dónde va.
    void decodeTextures(const std::vector<const Mesh*>& meshes, std::atomic<int>& done, std::atomic<int>& total);
    // Entre estas dos, add() no vuelve a subir los arrays globales cada vez, sólo al final.
    void beginBatch() { batch = true; }
    void endBatch();
    // Se llama de vez en cuando mientras add() sube texturas (para que la ventana no parezca colgada).
    std::function<void()> onProgress;
    // Bindings 6, 9 y 10 del set: triángulos, materiales y todas las texturas (un array de descriptores).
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
    int addTexture(const Bc7Texture& t, bool srgb);
    void allocateTexture(Texture& out, uint32_t w, uint32_t h, uint32_t mips, VkFormat format);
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
    std::deque<MeshGPU> meshes; // (en una deque no se mueven al añadir otra)
    std::vector<std::string> meshNames;
    std::unordered_map<std::string, int> byName;
    uint32_t changes = 0;
    std::vector<TriangleGPU> triangles; // de todas las mallas, seguidos
    std::vector<float> allMaterials;    // ver "struct Material" del shader
    std::vector<std::string> names; // de cada material
    std::vector<Texture> textures; // la 0 es blanca de 1x1 (rellena los huecos del array)
    std::map<std::pair<size_t, bool>, int> pngIndex; // hash del PNG y srgb -> número de textura
    using TextureKey = std::pair<size_t, bool>;
    static TextureKey keyOf(const std::vector<uint8_t>& file, bool srgb);
    std::map<TextureKey, Bc7Texture> decoded; // lo que dejó decodeTextures() y aún no se ha subido
    bool batch = false;
    std::map<TextureKey, AlphaLevels> alphas; // el alfa de las texturas que recortan; sólo durante la carga
    const AlphaLevels* alphaOf(const Mesh::Material& m);
    Buffer triangleBuf, materialBuf;
    VkSampler sampler = VK_NULL_HANDLE;
};
