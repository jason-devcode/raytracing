#include "mesh_builder.h"

#include <algorithm>
#include <cmath>

uint32_t MeshBuilder::point(const Vec3& p) {
    lo = Vec3(std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z));
    hi = Vec3(std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z));
    P.push_back(p);
    return uint32_t(P.size()) - 1;
}
void MeshBuilder::corner(uint32_t i, const Vec3& n, float u, float v) {
    I.push_back(i);
    N.push_back(n);
    UV.push_back(u);
    UV.push_back(v);
}

void MeshBuilder::quad(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, int mat, float u0, float v0, float u1, float v1) {
    Vec3 n = cross(b - a, d - a);
    if (length(n) < 1e-9f) n = cross(c - b, d - b);
    if (length(n) < 1e-9f) return;
    n = normalize(n);
    const uint32_t i[4] = {point(a), point(b), point(c), point(d)};
    corner(i[0], n, u0, v0);
    corner(i[1], n, u1, v0);
    corner(i[2], n, u1, v1);
    corner(i[0], n, u0, v0);
    corner(i[2], n, u1, v1);
    corner(i[3], n, u0, v1);
    tmat.insert(tmat.end(), {mat, mat});
}

void MeshBuilder::panel(const Vec3& o, const Vec3& x, const Vec3& y, float w, float h, int mat, float tile) {
    if (w <= 1e-4f || h <= 1e-4f) return;
    // Las UV salen de la posición, así que dos paneles seguidos casan.
    const float u = dot(o, x) / tile, v = dot(o, y) / tile;
    quad(o, o + x * w, o + x * w + y * h, o + y * h, mat, u, v, u + w / tile, v + h / tile);
}

void MeshBuilder::triangle(const Vec3& a, const Vec3& b, const Vec3& c, int mat, const float uv[6]) {
    Vec3 n = cross(b - a, c - a);
    if (length(n) < 1e-10f) return;
    n = normalize(n);
    corner(point(a), n, uv[0], uv[1]);
    corner(point(b), n, uv[2], uv[3]);
    corner(point(c), n, uv[4], uv[5]);
    tmat.push_back(mat);
}

void MeshBuilder::triangleSmooth(const Vec3 p[3], const Vec3 n[3], const float uv[6], int mat) {
    if (length(cross(p[1] - p[0], p[2] - p[0])) < 1e-10f) return;
    for (int k = 0; k < 3; ++k) corner(point(p[k]), n[k], uv[2 * k], uv[2 * k + 1]);
    tmat.push_back(mat);
}

void MeshBuilder::box(const Vec3& a, const Vec3& b, int mat, float tile, int faces) {
    const Vec3 X(1, 0, 0), Y(0, 1, 0), Z(0, 0, 1);
    const Vec3 s = b - a;
    if (faces & 1) panel(Vec3(a.x, a.y, a.z), Z, Y, s.z, s.y, mat, tile);
    if (faces & 2) panel(Vec3(b.x, a.y, b.z), -Z, Y, s.z, s.y, mat, tile);
    if (faces & 4) panel(Vec3(a.x, a.y, a.z), X, Z, s.x, s.z, mat, tile);
    if (faces & 8) panel(Vec3(a.x, b.y, b.z), X, -Z, s.x, s.z, mat, tile);
    if (faces & 16) panel(Vec3(b.x, a.y, a.z), -X, Y, s.x, s.y, mat, tile);
    if (faces & 32) panel(Vec3(a.x, a.y, b.z), X, Y, s.x, s.y, mat, tile);
}

void MeshBuilder::cylinder(const Vec3& a, const Vec3& b, float ra, float rb, int sides, int mat, bool caps) {
    const Vec3 d = normalize(b - a), x = normalize(cross(d, std::fabs(d.y) < 0.9f ? Vec3(0, 1, 0) : Vec3(1, 0, 0))), y = cross(d, x);
    const float h = length(b - a);
    const auto rim = [&](int k) {
        const float t = 6.2831853f * float(k) / float(sides);
        return x * std::cos(t) + y * std::sin(t);
    };
    for (int k = 0; k < sides; ++k) {
        const Vec3 n0 = rim(k), n1 = rim(k + 1), p00 = a + n0 * ra, p10 = a + n1 * ra, p01 = b + n0 * rb, p11 = b + n1 * rb;
        const float u0 = float(k) / sides, u1 = float(k + 1) / sides;
        const Vec3 q0[3] = {p00, p10, p11}, m0[3] = {n0, n1, n1}, q1[3] = {p00, p11, p01}, m1[3] = {n0, n1, n0};
        const float t0[6] = {u0, 0, u1, 0, u1, h}, t1[6] = {u0, 0, u1, h, u0, h};
        triangleSmooth(q0, m0, t0, mat);
        triangleSmooth(q1, m1, t1, mat);
        if (caps) {
            const float uv[6] = {0.5f, 0.5f, 0.5f + 0.5f * std::cos(u0 * 6.283f), 0.5f + 0.5f * std::sin(u0 * 6.283f), 0.5f + 0.5f * std::cos(u1 * 6.283f), 0.5f + 0.5f * std::sin(u1 * 6.283f)};
            triangle(b, p01, p11, mat, uv);
            triangle(a, p10, p00, mat, uv);
        }
    }
}

void MeshBuilder::tube(const std::vector<Vec3>& path, float r, int sides, int mat) {
    for (size_t i = 0; i + 1 < path.size(); ++i)
        if (length(path[i + 1] - path[i]) > 1e-4f) cylinder(path[i], path[i + 1], r, r, sides, mat);
}

Mesh MeshBuilder::finish(std::vector<Mesh::Material> own) {
    Mesh m;
    m.gpuOnly = true;
    m.setParts(std::move(P), std::move(I), std::move(N), std::move(UV), std::move(tmat), std::move(own));
    *this = MeshBuilder();
    return m;
}
