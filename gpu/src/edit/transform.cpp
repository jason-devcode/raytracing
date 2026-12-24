#include "transform.h"

#include <cmath>
#include <cstring>

namespace {
constexpr float kRadians = 0.017453292519943295f;
}

void toMatrix(const Transform& t, Xform& m) {
    const float cx = std::cos(t.rotation.x * kRadians), sx = std::sin(t.rotation.x * kRadians);
    const float cy = std::cos(t.rotation.y * kRadians), sy = std::sin(t.rotation.y * kRadians);
    const float cz = std::cos(t.rotation.z * kRadians), sz = std::sin(t.rotation.z * kRadians);
    const float r[3][3] = {{cy * cz + sy * sx * sz, -cy * sz + sy * sx * cz, sy * cx}, {cx * sz, cx * cz, -sx}, {-sy * cz + cy * sx * sz, sy * sz + cy * sx * cz, cy * cx}};
    const float s[3] = {t.scale.x, t.scale.y, t.scale.z}, p[3] = {t.position.x, t.position.y, t.position.z};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) m[i][j] = r[i][j] * s[j];
        m[i][3] = p[i];
    }
}

bool fromMatrix(const Xform& m, Transform& t) {
    Vec3 c[3] = {{m[0][0], m[1][0], m[2][0]}, {m[0][1], m[1][1], m[2][1]}, {m[0][2], m[1][2], m[2][2]}};
    float s[3] = {length(c[0]), length(c[1]), length(c[2])};
    for (float v : s)
        if (v < 1e-9f) return false;
    if (dot(cross(c[0], c[1]), c[2]) < 0) s[0] = -s[0]; // en espejo
    for (int i = 0; i < 3; ++i) c[i] = c[i] / s[i];
    t.position = Vec3(m[0][3], m[1][3], m[2][3]);
    t.scale = Vec3(s[0], s[1], s[2]);
    const float up = c[2].y; // -sen(x)
    float x, y, z;
    const float flat = std::hypot(c[2].x, c[2].z);
    if (flat > 5e-4f) {
        x = std::atan2(-up, flat); // (más fino que el arcoseno cerca de la vertical)
        y = std::atan2(c[2].x, c[2].z);
        z = std::atan2(c[0].y, c[1].y);
    } else { // mirando justo arriba o abajo: rumbo y alabeo son el mismo giro
        x = up > 0 ? -1.5707963f : 1.5707963f;
        y = std::atan2(-c[0].z, c[0].x);
        z = 0;
    }
    t.rotation = Vec3(x, y, z) * (1 / kRadians);
    Xform back;
    toMatrix(t, back);
    const float size = std::fmax(std::fabs(s[0]), std::fmax(std::fabs(s[1]), std::fabs(s[2])));
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            if (std::fabs(back[i][j] - m[i][j]) > 2e-3f * size) return false;
    return true;
}

void multiply(const Xform& a, const Xform& b, Xform& out) {
    Xform r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j) r[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j] + (j == 3 ? a[i][3] : 0.0f);
    std::memcpy(out, r, sizeof r);
}

bool invert(const Xform& m, Xform& out) {
    const Vec3 a(m[0][0], m[1][0], m[2][0]), b(m[0][1], m[1][1], m[2][1]), c(m[0][2], m[1][2], m[2][2]), p(m[0][3], m[1][3], m[2][3]);
    const float det = dot(a, cross(b, c));
    if (std::fabs(det) < 1e-20f) return false;
    const Vec3 r[3] = {cross(b, c) / det, cross(c, a) / det, cross(a, b) / det};
    for (int i = 0; i < 3; ++i) {
        out[i][0] = r[i].x;
        out[i][1] = r[i].y;
        out[i][2] = r[i].z;
        out[i][3] = -dot(r[i], p);
    }
    return true;
}
