#include "instances.h"
#include "mesh_library.h"

#include <cmath>
#include <cstring>

namespace {

// Una instancia y su entrada en objs[]. index: qué entrada es. Falso si esa malla no tiene esa parte.
bool describe(const UnitShapes& unit, const Xform& m, const Xform& prev, const ObjectLook& look, uint32_t index, VkAccelerationStructureInstanceKHR& vi, ObjGPU& o) {
    const bool glass = look.part == MeshPart::Glass, cutout = look.part == MeshPart::Cutout;
    const MeshGPU* mesh = look.mesh;
    const AccelStruct& blas = mesh ? (glass ? mesh->glassBlas : cutout ? mesh->cutoutBlas : mesh->blas) : look.kind == kKindBox ? unit.box : unit.sphere;
    if (!blas.handle) return false;
    std::memcpy(&vi.transform, m, sizeof(Xform));
    vi.instanceCustomIndex = index;
    // Las bombillas (0x02) y el cristal (0x04) no hacen sombra: los rayos de sombra y de
    // oclusión sólo miran 0x01 (ver el shader).
    vi.mask = glass || look.glassMask ? 0x04 : look.kind == kKindBulb ? 0x02 : 0x01;
    vi.instanceShaderBindingTableRecordOffset = 0;
    vi.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    vi.accelerationStructureReference = blas.address;
    put(o.albedoRefl, look.albedo, look.reflectivity);
    o.info[0] = look.kind;
    o.info[1] = look.seed;
    o.info[2] = look.material;
    o.info[3] = !mesh ? 0 : glass ? mesh->firstGlassTriangle : cutout ? mesh->firstCutoutTriangle : mesh->firstTriangle;
    std::memcpy(o.prev, prev, sizeof(Xform));
    const Vec3 center = mesh ? (mesh->bmin + mesh->bmax) * 0.5f : Vec3(0, 0, 0);
    o.extra[0] = look.boundRadius;
    o.extra[1] = center.x;
    o.extra[2] = center.y;
    o.extra[3] = center.z;
    return true;
}

// 64 bytes de una vez: en la memoria de la tarjeta, una línea entera va mucho más deprisa que a trozos.
inline void copyInstance(VkAccelerationStructureInstanceKHR* to, const VkAccelerationStructureInstanceKHR& from) {
    static_assert(sizeof from == 64);
#ifdef __AVX512F__
    _mm512_storeu_si512(to, _mm512_loadu_si512(&from));
#else
    std::memcpy(to, &from, 64);
#endif
}

} // namespace

// ---------------------------------------------------------------- el buffer

void InstanceStore::init(VkContext& ctx) {
    vk = &ctx;
    buffer = vk->createBuffer(sizeof(ObjGPU) * (size_t(kStatic) + VkContext::kFramesInFlight * size_t(kDynamic)), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VkContext::Memory::Shared);
    heap.reset(kStatic);
    const float mn[3] = {-1, -1, -1}, mx[3] = {1, 1, 1};
    unit.sphere = buildBlasAabb(*vk, mn, mx);
    const float v[24] = {-1, -1, -1, 1, -1, -1, -1, 1, -1, 1, 1, -1, -1, -1, 1, 1, -1, 1, -1, 1, 1, 1, 1, 1};
    const uint32_t idx[36] = {0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4,
                              2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5};
    const VkBufferUsageFlags asInput = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    boxVertices = vk->createBuffer(sizeof v, asInput, false);
    boxIndices = vk->createBuffer(sizeof idx, asInput, false);
    vk->upload(boxVertices, v, sizeof v);
    vk->upload(boxIndices, idx, sizeof idx);
    unit.box = buildBlasTriangles(*vk, boxVertices, 8, boxIndices, 12);
}

void InstanceStore::destroy() {
    if (!vk) return;
    destroyAccel(*vk, unit.sphere);
    destroyAccel(*vk, unit.box);
    for (Buffer* b : {&buffer, &boxVertices, &boxIndices}) vk->destroyBuffer(*b);
    vk = nullptr;
}

void InstanceStore::beginFrame() {
    ++frame;
    size_t left = 0;
    for (const Retired& r : retired)
        if (frame - r.frame > uint64_t(VkContext::kFramesInFlight)) heap.release(r.first, r.count);
        else retired[left++] = r;
    retired.resize(left);
}

uint32_t InstanceStore::allocate(const InstanceBatch* who, uint32_t count) {
    const uint32_t first = heap.allocate(count);
    if (first != RangeAllocator::kNone) placed[first] = who;
    return first;
}

void InstanceStore::retire(uint32_t first, uint32_t count) {
    placed.erase(first);
    retired.push_back({first, count, frame}); // la tarjeta puede estar leyéndolo todavía
}

ObjectId InstanceStore::staticOwner(uint32_t object) const {
    auto it = placed.upper_bound(object);
    if (it == placed.begin()) return 0;
    --it;
    const uint32_t i = object - it->first;
    return i < it->second->size() ? it->second->owner(i) : 0;
}

// ---------------------------------------------------------------- lo quieto

InstanceBatch::~InstanceBatch() {
    if (first != RangeAllocator::kNone) store.retire(first, uint32_t(instances.size()));
}

void InstanceBatch::add(const Xform& m, const ObjectLook& look, ObjectId owner) {
    VkAccelerationStructureInstanceKHR vi;
    ObjGPU o;
    if (!describe(store.shapes(), m, m, look, 0, vi, o)) return;
    instances.push_back(vi);
    objects.push_back(o);
    owners.push_back(owner);
    const Vec3 c = transformPoint(m, look.mesh ? (look.mesh->bmin + look.mesh->bmax) * 0.5f : Vec3(0, 0, 0));
    const size_t i = instances.size() - 1;
    if (i % 16 == 0) // cull() lee de 16 en 16
        for (auto* v : {&x, &y, &z, &radius}) v->resize(i + 16, 0.0f);
    x[i] = c.x;
    y[i] = c.y;
    z[i] = c.z;
    radius[i] = look.boundRadius;
}

void InstanceBatch::addMesh(const Xform& m, ObjectLook look, ObjectId owner) {
    for (MeshPart part : kAllParts) {
        look.part = part;
        add(m, look, owner);
    }
}

bool InstanceBatch::place() {
    if (first != RangeAllocator::kNone) return true;
    if (instances.empty()) return false;
    first = store.allocate(this, uint32_t(instances.size()));
    if (first == RangeAllocator::kNone) return false;
    std::memcpy(store.data() + first, objects.data(), objects.size() * sizeof(ObjGPU));
    for (size_t i = 0; i < instances.size(); ++i) instances[i].instanceCustomIndex = first + uint32_t(i);
    objects = {};
    return true;
}

// ---------------------------------------------------------------- el fotograma

InstanceBuilder::InstanceBuilder(InstanceStore& s, int slot, VkAccelerationStructureInstanceKHR* instances, uint32_t cap, std::vector<ObjectId>& who)
    : store(s), out(instances), objects(s.data() + s.dynamicBase(slot)), owners(who), base(s.dynamicBase(slot)), capacity(cap) {
    owners.clear();
}

void InstanceBuilder::add(const Xform& m, const Xform& prev, const ObjectLook& look, ObjectId owner) {
    if (count >= capacity || dynamic >= InstanceStore::kDynamic) return;
    VkAccelerationStructureInstanceKHR vi;
    ObjGPU o;
    if (!describe(store.shapes(), m, prev, look, base + dynamic, vi, o)) return;
    copyInstance(out + count++, vi);
    std::memcpy(objects + dynamic++, &o, sizeof o);
    owners.push_back(owner);
}

void InstanceBuilder::addMesh(const Xform& m, const Xform& prev, ObjectLook look, ObjectId owner) {
    for (MeshPart part : kAllParts) {
        look.part = part;
        add(m, prev, look, owner);
    }
}

void InstanceBuilder::add(InstanceBatch& batch, const CullRule* rule) {
    const size_t n = batch.size();
    if (!batch.place()) { // no cabe entre lo quieto: como si se moviera
        for (size_t i = 0; i < n && count < capacity && dynamic < InstanceStore::kDynamic; ++i) {
            uint64_t bit = 1;
            if (rule) cull(&batch.x[i & ~size_t(15)], &batch.y[i & ~size_t(15)], &batch.z[i & ~size_t(15)], &batch.radius[i & ~size_t(15)], 16, *rule, &bit), bit = bit >> (i & 15) & 1;
            if (!bit) continue;
            VkAccelerationStructureInstanceKHR vi = batch.instances[i];
            vi.instanceCustomIndex = base + dynamic;
            copyInstance(out + count++, vi);
            std::memcpy(objects + dynamic++, &batch.objects[i], sizeof(ObjGPU));
            owners.push_back(batch.owners[i]);
        }
        return;
    }
    if (!rule) {
        const size_t take = std::min<size_t>(n, capacity - count);
        std::memcpy(out + count, batch.instances.data(), take * sizeof *out);
        count += uint32_t(take);
        return;
    }
    // La máscara, a trozos que caben en la pila; de cada palabra se sacan los bits encendidos, uno a uno.
    constexpr size_t kChunk = 4096;
    uint64_t keep[kChunk / 64];
    for (size_t at = 0; at < n; at += kChunk) {
        const size_t m = std::min(kChunk, n - at);
        cull(&batch.x[at], &batch.y[at], &batch.z[at], &batch.radius[at], m, *rule, keep);
        for (size_t w = 0; w < (m + 63) / 64; ++w) {
            uint64_t b = keep[w];
            if (count + 64 > capacity) return;
            while (b) {
                copyInstance(out + count++, batch.instances[at + w * 64 + size_t(__builtin_ctzll(b))]);
                b &= b - 1; // apaga el más bajo
            }
        }
    }
}

// ---------------------------------------------------------------- transformaciones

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
