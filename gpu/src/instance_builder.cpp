#include "instance_builder.h"
#include "mesh_library.h"

#include <cmath>
#include <cstring>

void InstanceBuilder::add(const Xform& m, const Xform& prev, ObjKind kind, const Vec3& albedo, float refl,
                          uint32_t seed, float boundRadius, ObjMaterial material, const MeshGPU* mesh, MeshPart part,
                          bool glassMask) {
    if (inst.size() >= kMaxObjects) return;
    const bool glassPart = part == MeshPart::Glass, cutout = part == MeshPart::Cutout;
    const AccelStruct* blas = mesh ? (glassPart ? &mesh->glassBlas : cutout ? &mesh->cutoutBlas : &mesh->blas)
                                   : (kind == kKindBox ? &boxBlas : &sphereBlas);
    if (!blas->handle) return;
    const uint32_t i = uint32_t(inst.size());
    VkAccelerationStructureInstanceKHR vi{};
    std::memcpy(&vi.transform, m, sizeof(float) * 12);
    vi.instanceCustomIndex = i;
    // Las bombillas (0x02) y el cristal (0x04) no hacen sombra: los rayos de sombra y de
    // oclusión sólo miran 0x01 (ver el shader).
    vi.mask = (glassPart || glassMask) ? 0x04 : (kind == kKindBulb ? 0x02 : 0x01);
    vi.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    vi.accelerationStructureReference = blas->address;
    inst.push_back(vi);
    ObjGPU& o = objs[i];
    put(o.albedoRefl, albedo, refl);
    o.info[0] = kind;
    o.info[1] = seed;
    o.info[2] = material;
    o.info[3] = !mesh       ? 0
                : glassPart ? mesh->firstGlassTriangle
                : cutout    ? mesh->firstCutoutTriangle
                            : mesh->firstTriangle;
    std::memcpy(o.prev, prev, sizeof(float) * 12);
    const Vec3 center = mesh ? (mesh->bmin + mesh->bmax) * 0.5f : Vec3(0, 0, 0);
    o.extra[0] = boundRadius;
    o.extra[1] = center.x;
    o.extra[2] = center.y;
    o.extra[3] = center.z;
}

void boxTransform(const Vec3& c, const Vec3& half, Xform& m) {
    std::memset(m, 0, sizeof(float) * 12);
    m[0][0] = half.x;
    m[1][1] = half.y;
    m[2][2] = half.z;
    m[0][3] = c.x;
    m[1][3] = c.y;
    m[2][3] = c.z;
}

// La esfera unidad escalada por r y trasladada a c.
void sphereTransform(const Sphere& s, Xform& m) {
    std::memset(m, 0, sizeof(float) * 12);
    m[0][0] = m[1][1] = m[2][2] = s.radius;
    m[0][3] = s.center.x;
    m[1][3] = s.center.y;
    m[2][3] = s.center.z;
}

// Malla instanciada: mundo = pos + rotY((p - pivot) * escala).
void meshTransform(const MeshInstance& mi, Xform& m) {
    const float c = std::cos(mi.yaw), s = std::sin(mi.yaw), k = mi.scale;
    const float r[3][3] = {{c * k, 0, s * k}, {0, k, 0}, {-s * k, 0, c * k}};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) m[i][j] = r[i][j];
        m[i][3] = (&mi.pos.x)[i] - (r[i][0] * mi.pivot.x + r[i][1] * mi.pivot.y + r[i][2] * mi.pivot.z);
    }
}

void rotatedBox(const Vec3& c, const Vec3& half, float yaw, float tilt, Xform& m) {
    const float cy = std::cos(yaw), sy = std::sin(yaw), ct = std::cos(tilt), st = std::sin(tilt);
    // R = Ry(yaw) · Rx(tilt); columnas escaladas por half.
    const float R[3][3] = {{cy, sy * st, sy * ct}, {0, ct, -st}, {-sy, cy * st, cy * ct}};
    for (int i = 0; i < 3; ++i) {
        m[i][0] = R[i][0] * half.x;
        m[i][1] = R[i][1] * half.y;
        m[i][2] = R[i][2] * half.z;
    }
    m[0][3] = c.x;
    m[1][3] = c.y;
    m[2][3] = c.z;
}

uint32_t hashU(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
