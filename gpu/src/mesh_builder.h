// Para modelar por código: junta caras, cajas, cilindros y trozos de otras mallas en una sola, cada cual con su
// material (un número en una lista común) y sus UV en metros.
#pragma once
#include "mesh.h"

#include <vector>

class MeshBuilder {
public:
    // Cuadrilátero a-b-c-d (en ese orden mira hacia donde apunta (b-a)x(d-a)). uv: las de a y las de c.
    void quad(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, int mat, float u0, float v0, float u1, float v1);
    // Rectángulo desde o, de w a lo largo de x y h a lo largo de y, con la textura midiendo tile metros.
    void panel(const Vec3& o, const Vec3& x, const Vec3& y, float w, float h, int mat, float tile = 1.0f);
    void triangle(const Vec3& a, const Vec3& b, const Vec3& c, int mat, const float uv[6]);
    void triangleSmooth(const Vec3 p[3], const Vec3 n[3], const float uv[6], int mat);
    // faces: bits 1 -x, 2 +x, 4 -y, 8 +y, 16 -z, 32 +z.
    void box(const Vec3& lo, const Vec3& hi, int mat, float tile = 1.0f, int faces = 63);
    void cylinder(const Vec3& a, const Vec3& b, float ra, float rb, int sides, int mat, bool caps = false);
    void tube(const std::vector<Vec3>& path, float r, int sides, int mat);
    // Copia de otra malla los triángulos de los nodos que cumplan pick; at: dónde queda su origen, tras girar yaw.
    // materials: a qué material corresponde cada uno de los suyos (se añaden aparte).
    template <class Pick> void append(const Mesh& m, Pick pick, const Vec3& at, float yaw, float scale, int firstMaterial);
    size_t triangles() const { return tmat.size(); }
    Vec3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    Mesh finish(std::vector<Mesh::Material> own = {}); // la deja vacía

private:
    uint32_t point(const Vec3& p);
    void corner(uint32_t i, const Vec3& n, float u, float v);
    std::vector<Vec3> P, N;
    std::vector<uint32_t> I;
    std::vector<float> UV;
    std::vector<int> tmat;
};

template <class Pick> void MeshBuilder::append(const Mesh& m, Pick pick, const Vec3& at, float yaw, float scale, int firstMaterial) {
    const float c = std::cos(yaw), s = std::sin(yaw);
    const auto turn = [&](const Vec3& v) { return Vec3(c * v.x + s * v.z, v.y, -s * v.x + c * v.z); };
    std::vector<int> map(m.positions().size(), -1);
    for (size_t t = 0; t < m.triangleCount(); ++t) {
        const int node = m.triangleNodes().empty() ? 0 : m.triangleNodes()[t];
        if (!pick(m.nodeNames().empty() ? std::string() : m.nodeNames()[size_t(node)])) continue;
        for (size_t k = 0; k < 3; ++k) {
            const uint32_t i = m.indices()[3 * t + k];
            if (map[i] < 0) map[i] = int(point(turn(m.positions()[i] * scale) + at));
            corner(uint32_t(map[i]), turn(m.cornerNormals()[3 * t + k]), m.cornerUVs()[6 * t + 2 * k], m.cornerUVs()[6 * t + 2 * k + 1]);
        }
        tmat.push_back(firstMaterial + std::max(m.triangleMaterials()[t], 0));
    }
}
