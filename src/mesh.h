// Mallas de triángulos cargadas desde .obj, con un BVH para acelerar los rayos.
//
// Un BVH (Bounding Volume Hierarchy) es un árbol de cajas: la raíz envuelve toda la malla,
// cada nodo se parte en dos cajas hijas, y las hojas contienen unos pocos triángulos. Un
// rayo que no toca una caja se salta todo lo que hay dentro. Así, en vez de probar los
// ~6.000 triángulos de la tetera, cada rayo prueba unas pocas decenas de cajas y triángulos.
#pragma once
#include "math.h"
#include "simd.h"
#include <cstdint>
#include <string>
#include <vector>

class Mesh {
public:
    // Material (de un .mtl o de un glTF): color difuso, textura difusa, cuánto refleja y
    // cuánta luz emite (faros, pilotos).
    struct Material {
        std::string name;
        Vec3 kd{0.8f, 0.8f, 0.8f};
        std::string texture;              // ruta completa de la textura ("" = sin textura)
        std::vector<uint8_t> textureData; // o la textura metida en el archivo (PNG/JPG de un .glb)
        float reflectivity = 0.2f;
        Vec3 emission{0, 0, 0};
        // Mapa de normales (sólo glTF, PNG metido en el archivo) y cuánto se nota (0 = nada).
        std::vector<uint8_t> normalTextureData;
        float normalScale = 1.0f;
        // Pintura con barniz: el mapa de normales (los copos metálicos) está debajo del barniz,
        // así que no afecta a los reflejos, que vienen del barniz liso.
        bool clearcoat = false;
        // Cristal (glTF: KHR_materials_transmission): la luz lo atraviesa. kd es su tinte.
        float transmission = 0.0f;
        // Transformación de las UV de cada textura (KHR_texture_transform), en filas:
        //   u' = m[0]·u + m[1]·v + m[2]      v' = m[3]·u + m[4]·v + m[5]
        // Así una textura pequeña se repite muchas veces (la tapicería, x200) sin cambiar la malla.
        float baseUV[6] = {1, 0, 0, 0, 1, 0};
        float normalUV[6] = {1, 0, 0, 0, 1, 0};
        // Material físico (metal y rugosidad de verdad, no la reflectividad de arriba). Lo marcan
        // las escenas exportadas con gpu/tools/export_blend.py (extra "rt_pbr" del glTF) y sólo lo
        // usa la versión GPU, en los escenarios de interior.
        bool pbr = false;
        float roughness = 1.0f, metallic = 0.0f, specular = 1.0f;
        std::vector<uint8_t> roughTextureData;    // PNG: G = rugosidad, B = metal (multiplican)
        std::vector<uint8_t> emissiveTextureData; // PNG: multiplica a emission
        bool decal = false;                       // calcomanía: tinta sobre otra superficie
        // Superficies que el shader termina de dibujar él (sólo la ciudad, ver rt/city.glsl): suelos, ventanas
        // con habitación detrás, neones... param es un ajuste según cuál sea.
        int kind = 0;
        float param = 0.0f;
        bool leaf = false;                        // una hoja: la luz la atraviesa
        bool backdrop = false;                    // el paisaje de una ventana: se ve, pero no ilumina
        bool alphaTest = false;                   // recortado por el alfa de la textura de color
    };

    // Sólo para la GPU: no construir el BVH de la CPU (en una escena de millones de triángulos es lo que
    // más tarda). Ponerlo antes de cargar.
    bool gpuOnly = false;
    // Tratar todos los materiales como físicos (metal y rugosidad de verdad), sin la marca rt_pbr.
    bool allPbr = false;

    // Carga un .obj (o un .gltf/.glb, según la extensión; ver loadGltf).
    // Del .obj: vértices "v", coordenadas de textura "vt", normales "vn", caras "f" de 3 o más
    // lados, y materiales ("mtllib" + "usemtl"). Todo menos "v" y "f" es opcional.
    bool load(const std::string& path, std::string& error);
    // glTF 2.0 (el formato de Khronos): todas las mallas de la escena, cada una con la
    // transformación de su nodo, juntas en una sola; materiales PBR traducidos a los nuestros.
    bool loadGltf(const std::string& path, std::string& error);
    // Malla generada por código (no leída de un archivo): posiciones, índices (3 por triángulo)
    // y UV por esquina (2 por esquina). Normales de cada cara, sin materiales.
    void setTriangles(std::vector<Vec3> positions, std::vector<uint32_t> indices, std::vector<float> cornerUV);

    // Rayo en espacio del objeto. d no tiene por qué estar normalizado (así t es la misma
    // que en el mundo aunque el objeto esté escalado). tMax: impacto más cercano conocido.
    // anyHit: basta con saber si hay algún impacto (rayos de sombra).
    bool intersect(const Vec3& o, const Vec3& d, float tMax, bool anyHit, float& t, int& tri, float& u,
                   float& v) const;

    // Lo mismo para W rayos a la vez (paquetes SIMD). tBest entra con el impacto más cercano
    // conocido por carril y sale actualizado. Devuelve qué carriles han chocado con la malla.
    simd::vmask intersectPacket(const simd::vfloat o[3], const simd::vfloat d[3], simd::vmask active, bool anyHit,
                                simd::vfloat& tBest, simd::vint& tri, simd::vfloat& u, simd::vfloat& v) const;

    // Malla ya montada (mesh_builder.h): normales y UV por esquina, y material de cada triángulo.
    void setParts(std::vector<Vec3> positions, std::vector<uint32_t> indices, std::vector<Vec3> cornerNormal,
                  std::vector<float> cornerUV, std::vector<int> triangleMaterial, std::vector<Material> materials);
    // De qué nodo del glTF viene cada triángulo (sólo con gpuOnly: si no, el BVH los reordena).
    const std::vector<int>& triangleNodes() const { return tnode; }
    const std::vector<std::string>& nodeNames() const { return nodeName; }
    std::vector<Material>& editMaterials() { return mats; }

    // Normal suave (interpolada entre las de los 3 vértices) en espacio del objeto.
    Vec3 normalAt(int tri, float u, float v) const;

    // Distancia horizontal (xz) máxima de un vértice al punto c: el radio que ocupa la malla
    // vista desde arriba al girar alrededor de c.
    float maxRadiusXZ(const Vec3& c) const;

    // Datos crudos (para subirlos a la GPU). Los triángulos están en el orden del BVH.
    const std::vector<Vec3>& positions() const { return pos; }
    const std::vector<Vec3>& normals() const { return nrm; }
    const std::vector<uint32_t>& indices() const { return idx; }
    // Por esquina de triángulo (3 por triángulo): normal y coordenadas de textura (u, v).
    // Por esquina y no por vértice porque un mismo vértice puede tener normales o UVs
    // distintas en cada cara (aristas vivas, costuras de la textura).
    const std::vector<Vec3>& cornerNormals() const { return cnrm; }
    const std::vector<float>& cornerUVs() const { return cuv; }
    // Tangente por esquina (x, y, z, w): con la normal forman la base del mapa de normales; la
    // bitangente es cross(normal, tangente) · w (w = ±1 según si la textura está en espejo).
    const std::vector<float>& cornerTangents() const { return ctan; }
    // Material de cada triángulo (-1 = sin material) y la lista de materiales.
    const std::vector<int>& triangleMaterials() const { return tmat; }
    const std::vector<Material>& materials() const { return mats; }

    Vec3 boundsMin() const { return bmin; }
    Vec3 boundsMax() const { return bmax; }
    size_t triangleCount() const { return idx.size() / 3; }
    size_t nodeCount() const { return nodes.size(); }

private:
    struct Node {
        Vec3 bmin, bmax;
        int first; // hoja: primer triángulo; nodo interno: índice del hijo izquierdo (el derecho es first+1)
        int count; // hoja: nº de triángulos; nodo interno: 0
    };
    void build();
    int buildNode(int nodeIndex, int begin, int end, std::vector<int>& order, const std::vector<Vec3>& centroids,
                  const std::vector<Vec3>& tmin, const std::vector<Vec3>& tmax, int depth);

    bool loadMtl(const std::string& path);
    // Tangentes de las esquinas que no la traen (w == 0), a partir de cómo cambian las UV
    // sobre el triángulo.
    void computeMissingTangents();

    std::vector<Vec3> pos, nrm;  // por vértice
    std::vector<uint32_t> idx;   // 3 índices por triángulo (reordenados según el BVH)
    std::vector<Vec3> cnrm;      // normal por esquina
    std::vector<float> cuv;      // (u, v) por esquina
    std::vector<float> ctan;     // tangente (x, y, z, w) por esquina
    std::vector<int> tmat;       // material por triángulo
    std::vector<int> tnode;
    std::vector<std::string> nodeName;
    std::vector<Material> mats;
    std::vector<Node> nodes;
    // Triángulos precalculados para Möller-Trumbore, en SoA: vértice 0 y dos aristas.
    std::vector<float> p0x, p0y, p0z, e1x, e1y, e1z, e2x, e2y, e2z;
    Vec3 bmin, bmax;
};
