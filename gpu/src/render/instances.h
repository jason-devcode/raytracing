// Los objetos de un fotograma. Cada uno es una instancia en el TLAS (qué BLAS y con qué transformación) y una entrada en objs[] del
// shader (material, transformación del fotograma anterior para los motion vectors...).
//
//   InstanceBuilder  lo que se mueve: se escribe entero en cada fotograma.
//   InstanceBatch    lo quieto: se prepara una vez, sus datos se quedan en la tarjeta y en cada fotograma sólo se elige, con una
//                    máscara de bits, qué instancias entran.
//   InstanceStore    el buffer donde viven los dos.
//
// Cada objeto lleva un ObjectId, que dice qué es: así se sabe qué hay bajo el ratón (edit/).
#pragma once
#include "accel.h"
#include "culling.h"
#include "gpu_types.h"
#include "range_allocator.h"
#include "raytracer.h"

#include <map>
#include <memory>
#include <vector>

struct MeshGPU;
using Xform = float[3][4]; // objeto -> mundo, 3x4 por filas (como VkTransformMatrixKHR)

// 0: nada que se pueda señalar. Con el bit alto, algo que genera un escenario; si no, una entidad de la escena editable.
using ObjectId = uint64_t;
inline constexpr ObjectId kProcedural = 1ull << 63;

// Qué parte de una malla (cada una tiene su BLAS): la maciza, la recortada por alfa o el cristal.
enum class MeshPart { Solid, Cutout, Glass };
inline constexpr MeshPart kAllParts[] = {MeshPart::Solid, MeshPart::Cutout, MeshPart::Glass};

// Cómo es un objeto, aparte de dónde está.
struct ObjectLook {
    ObjKind kind = kKindMesh;
    Vec3 albedo{1, 1, 1};
    float reflectivity = 0;
    uint32_t seed = 0;
    float boundRadius = 1;
    ObjMaterial material = kMatMesh;
    const MeshGPU* mesh = nullptr; // si no, la esfera o la caja, según kind
    MeshPart part = MeshPart::Solid;
    bool glassMask = false;        // no hace sombra, aunque no sea la parte de cristal
};

// Las formas que no son mallas.
struct UnitShapes {
    AccelStruct sphere; // una caja que envuelve a la esfera unidad (el shader resuelve la esfera)
    AccelStruct box;    // [-1, 1]^3 en triángulos: el hardware la resuelve solo
};

class InstanceBatch;

class InstanceStore {
public:
    static constexpr uint32_t kStatic = 1u << 18, kDynamic = 1u << 17; // objetos quietos, y móviles en cada fotograma
    void init(VkContext& vk);
    void destroy();
    const Buffer& objects() const { return buffer; }
    const UnitShapes& shapes() const { return unit; }
    void beginFrame(); // lo soltado hace ya dos fotogramas vuelve a estar libre
    ObjGPU* data() const { return static_cast<ObjGPU*>(buffer.mapped); } // sólo escribir
    uint32_t dynamicBase(int slot) const { return kStatic + uint32_t(slot) * kDynamic; }
    ObjectId staticOwner(uint32_t object) const;
    uint32_t staticFree() const { return heap.free(); }

private:
    friend class InstanceBatch;
    uint32_t allocate(const InstanceBatch* who, uint32_t count);
    void retire(uint32_t first, uint32_t count);
    struct Retired {
        uint32_t first, count;
        uint64_t frame;
    };
    VkContext* vk = nullptr;
    Buffer buffer, boxVertices, boxIndices;
    UnitShapes unit;
    RangeAllocator heap;
    std::map<uint32_t, const InstanceBatch*> placed;
    std::vector<Retired> retired;
    uint64_t frame = 0;
};

class InstanceBatch {
public:
    explicit InstanceBatch(InstanceStore& store) : store(store) {}
    ~InstanceBatch();
    InstanceBatch(const InstanceBatch&) = delete;
    InstanceBatch& operator=(const InstanceBatch&) = delete;

    void add(const Xform& m, const ObjectLook& look, ObjectId owner = 0); // con su centro y su radio, para descartarlo
    void addMesh(const Xform& m, ObjectLook look, ObjectId owner = 0);    // todas las partes de look.mesh
    size_t size() const { return instances.size(); }
    ObjectId owner(size_t i) const { return owners[i]; }

private:
    friend class InstanceBuilder;
    bool place(); // sus datos, a la tarjeta (la primera vez que se usa)
    InstanceStore& store;
    std::vector<VkAccelerationStructureInstanceKHR> instances;
    std::vector<ObjGPU> objects; // hasta que se suben
    std::vector<ObjectId> owners;
    std::vector<float> x, y, z, radius; // en columnas, para cull()
    uint32_t first = RangeAllocator::kNone;
};

class InstanceBuilder {
public:
    // Escribe directamente en la memoria de la tarjeta: out, las instancias del TLAS.
    InstanceBuilder(InstanceStore& store, int slot, VkAccelerationStructureInstanceKHR* out, uint32_t capacity, std::vector<ObjectId>& owners);

    // m / prev: transformación de este fotograma y del anterior.
    void add(const Xform& m, const Xform& prev, const ObjectLook& look, ObjectId owner = 0);
    void add(const Xform& m, const Xform& prev, ObjKind kind, const Vec3& albedo, float refl, uint32_t seed, float boundRadius,
             ObjMaterial material, const MeshGPU* mesh, MeshPart part = MeshPart::Solid, bool glassMask = false) {
        add(m, prev, ObjectLook{kind, albedo, refl, seed, boundRadius, material, mesh, part, glassMask});
    }
    void addMesh(const Xform& m, const Xform& prev, ObjectLook look, ObjectId owner = 0);
    void add(InstanceBatch& batch, const CullRule* rule = nullptr); // rule nula: entero
    size_t size() const { return count; }

private:
    InstanceStore& store;
    VkAccelerationStructureInstanceKHR* out;
    ObjGPU* objects;
    std::vector<ObjectId>& owners; // de los móviles
    uint32_t base, count = 0, dynamic = 0, capacity;
};

// Transformaciones de las formas básicas (la esfera y la caja unidad, [-1, 1]^3).
void boxTransform(const Vec3& center, const Vec3& half, Xform& m);
void sphereTransform(const Sphere& s, Xform& m);
void meshTransform(const MeshInstance& mi, Xform& m);
// Caja girada: yaw alrededor de y y luego inclinada tilt alrededor de x.
void rotatedBox(const Vec3& center, const Vec3& half, float yaw, float tilt, Xform& m);
inline constexpr Xform kIdentity = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
inline Vec3 transformPoint(const Xform& m, const Vec3& p) {
    return {m[0][0] * p.x + m[0][1] * p.y + m[0][2] * p.z + m[0][3], m[1][0] * p.x + m[1][1] * p.y + m[1][2] * p.z + m[1][3],
            m[2][0] * p.x + m[2][1] * p.y + m[2][2] * p.z + m[2][3]};
}

// Números al azar reproducibles a partir de una semilla.
uint32_t hashU(uint32_t x);
inline float hash01(uint32_t x) { return float(hashU(x) >> 8) * (1.0f / 16777216.0f); }
