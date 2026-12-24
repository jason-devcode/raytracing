// Construcción de las instancias de un fotograma: cada objeto es una instancia en el TLAS (qué
// BLAS y con qué transformación) y una entrada en objs[] del shader (material, transformación
// del fotograma anterior para los motion vectors...). Los escenarios sólo hablan con esto.
#pragma once
#include "accel.h"
#include "gpu_types.h"
#include "raytracer.h"

#include <vector>

struct MeshGPU;
using Xform = float[3][4]; // objeto -> mundo, 3x4 por filas (como VkTransformMatrixKHR)

// Qué parte de una malla (cada una tiene su BLAS): la opaca, la recortada por alfa o el cristal.
enum class MeshPart { Solid, Cutout, Glass };

class InstanceBuilder {
public:
    InstanceBuilder(std::vector<VkAccelerationStructureInstanceKHR>& instances, ObjGPU* objs,
                    const AccelStruct& sphereBlas, const AccelStruct& boxBlas)
        : inst(instances), objs(objs), sphereBlas(sphereBlas), boxBlas(boxBlas) {}

    // m / prev: transformación de este fotograma y del anterior. mesh: su BLAS (si no, la esfera
    // o la caja según kind). part: qué parte de la malla.
    // glassMask: máscara de cristal (no hace sombra) aunque no sea la parte de cristal.
    void add(const Xform& m, const Xform& prev, ObjKind kind, const Vec3& albedo, float refl, uint32_t seed,
             float boundRadius, ObjMaterial material, const MeshGPU* mesh, MeshPart part = MeshPart::Solid,
             bool glassMask = false);
    size_t size() const { return inst.size(); }

private:
    std::vector<VkAccelerationStructureInstanceKHR>& inst;
    ObjGPU* objs;
    const AccelStruct& sphereBlas;
    const AccelStruct& boxBlas;
};

// Transformaciones de las formas básicas (la esfera y la caja unidad, [-1, 1]^3).
void boxTransform(const Vec3& center, const Vec3& half, Xform& m);
void sphereTransform(const Sphere& s, Xform& m);
void meshTransform(const MeshInstance& mi, Xform& m);
// Caja girada: yaw alrededor de y y luego inclinada tilt alrededor de x.
void rotatedBox(const Vec3& center, const Vec3& half, float yaw, float tilt, Xform& m);

// Números al azar reproducibles a partir de una semilla.
uint32_t hashU(uint32_t x);
inline float hash01(uint32_t x) { return float(hashU(x) >> 8) * (1.0f / 16777216.0f); }
