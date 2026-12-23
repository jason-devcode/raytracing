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
    // Carga un .obj (vértices "v", normales "vn" opcionales, caras "f" de 3 o más lados).
    bool load(const std::string& path, std::string& error);

    // Rayo en espacio del objeto. d no tiene por qué estar normalizado (así t es la misma
    // que en el mundo aunque el objeto esté escalado). tMax: impacto más cercano conocido.
    // anyHit: basta con saber si hay algún impacto (rayos de sombra).
    bool intersect(const Vec3& o, const Vec3& d, float tMax, bool anyHit, float& t, int& tri, float& u,
                   float& v) const;

    // Lo mismo para W rayos a la vez (paquetes SIMD). tBest entra con el impacto más cercano
    // conocido por carril y sale actualizado. Devuelve qué carriles han chocado con la malla.
    simd::vmask intersectPacket(const simd::vfloat o[3], const simd::vfloat d[3], simd::vmask active, bool anyHit,
                                simd::vfloat& tBest, simd::vint& tri, simd::vfloat& u, simd::vfloat& v) const;

    // Normal suave (interpolada entre las de los 3 vértices) en espacio del objeto.
    Vec3 normalAt(int tri, float u, float v) const;

    // Distancia horizontal (xz) máxima de un vértice al punto c: el radio que ocupa la malla
    // vista desde arriba al girar alrededor de c.
    float maxRadiusXZ(const Vec3& c) const;

    // Datos crudos (para subirlos a la GPU). Los triángulos están en el orden del BVH.
    const std::vector<Vec3>& positions() const { return pos; }
    const std::vector<Vec3>& normals() const { return nrm; }
    const std::vector<uint32_t>& indices() const { return idx; }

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

    std::vector<Vec3> pos, nrm;  // por vértice
    std::vector<uint32_t> idx;   // 3 índices por triángulo (reordenados según el BVH)
    std::vector<Node> nodes;
    // Triángulos precalculados para Möller-Trumbore, en SoA: vértice 0 y dos aristas.
    std::vector<float> p0x, p0y, p0z, e1x, e1y, e1z, e2x, e2y, e2z;
    Vec3 bmin, bmax;
};
