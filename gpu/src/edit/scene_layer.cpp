#include "scene_layer.h"
#include "mesh_library.h"

#include <algorithm>
#include <cstring>

void SceneLayer::reset() {
    still.reset();
    before.clear();
    batched = last = 0;
}

// Las piezas de cada entidad visible: add(entidad, matriz, aspecto).
template <class Add> void SceneLayer::each(BuildContext& ctx, const Add& add) {
    for (const auto& [id, e] : doc.entities()) {
        if (!doc.visible(id)) continue;
        Xform m;
        doc.world(id, m);
        const float size = std::max({length(Vec3(m[0][0], m[1][0], m[2][0])), length(Vec3(m[0][1], m[1][1], m[2][1])), length(Vec3(m[0][2], m[1][2], m[2][2]))});
        ObjectLook look;
        look.albedo = e.tint;
        look.reflectivity = e.reflectivity;
        look.seed = id;
        if (e.shape == Entity::Shape::Mesh) {
            look.mesh = ctx.meshes.find(e.mesh);
            if (!look.mesh) {
                if (std::find(absent.begin(), absent.end(), e.mesh) == absent.end()) absent.push_back(e.mesh);
                continue;
            }
            look.boundRadius = 0.5f * size * length(look.mesh->bmax - look.mesh->bmin);
            for (MeshPart part : kAllParts) {
                look.part = part;
                add(id, m, look);
            }
        } else if (e.shape != Entity::Shape::Empty) {
            look.kind = e.shape == Entity::Shape::Box ? kKindBox : kKindSphere;
            look.material = kMatPlain;
            look.boundRadius = size;
            add(id, m, look);
        }
        if (e.light) { // la bombilla
            const Vec3 at(m[0][3], m[1][3], m[2][3]), c = e.light->color;
            Xform b;
            sphereTransform(Sphere{at, e.light->radius, Vec3(0, 0, 0), 0}, b);
            ObjectLook bulb;
            bulb.kind = kKindBulb;
            bulb.material = kMatPlain;
            bulb.albedo = c * (1.1f / std::max({c.x, c.y, c.z, 1e-3f}));
            bulb.boundRadius = e.light->radius;
            add(id, b, bulb);
        }
    }
}

void SceneLayer::build(BuildContext& ctx) {
    if (doc.entities().empty()) {
        if (still) reset();
        return;
    }
    if (meshes != ctx.meshes.version()) { // ha cambiado la biblioteca: lo preparado apunta a mallas que quizá ya no están
        reset();
        meshes = ctx.meshes.version();
    }
    for (const auto& [id, e] : doc.entities())
        if (e.light && doc.visible(id)) {
            Xform m;
            doc.world(id, m);
            ctx.lights.push_back({Vec3(m[0][3], m[1][3], m[2][3]), e.light->radius, e.light->color * e.light->intensity, e.light->range, true});
        }
    const uint64_t now = doc.revision();
    if (now != batched && now == last) { // ha pasado un fotograma sin cambios: al lote
        absent.clear();
        still = std::make_unique<InstanceBatch>(ctx.store);
        before.clear();
        each(ctx, [&](EntityId id, const Xform& m, const ObjectLook& look) {
            still->add(m, look, id);
            if (look.kind != kKindBulb || !before.count(id)) std::memcpy(before[id].data(), m, sizeof(Xform));
        });
        batched = now;
    }
    if (now == batched) {
        ctx.out.add(*still);
        return;
    }
    still.reset();
    absent.clear();
    std::unordered_map<EntityId, std::array<float, 12>> here;
    each(ctx, [&](EntityId id, const Xform& m, const ObjectLook& look) {
        Xform prev;
        const auto was = before.find(id);
        if (look.kind == kKindBulb) std::memcpy(prev, m, sizeof prev); // (tan pequeña que no se nota)
        else {
            std::memcpy(prev, was != before.end() ? was->second.data() : &m[0][0], sizeof prev);
            std::memcpy(here[id].data(), m, sizeof(Xform));
        }
        ctx.out.add(m, prev, look, id);
    });
    before.swap(here);
    last = now;
}
