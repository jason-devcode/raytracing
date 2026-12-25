#include "scenario.h"
#include "mesh_library.h"

#include <algorithm>

ScenarioList makeScenarios(const ScenePaths& p) {
    ScenarioList list;
    list.push_back(makeSeaScenario());
    list.push_back(makeValleyScenario());
    list.push_back(makeGarageScenario(p.garage));
    list.push_back(makePavilionScenario(p.pavilion));
    list.push_back(makeStudyScenario(p.study));
    list.push_back(makeCityScenario(p.city, p.center));
    list.push_back(makePlaneScenario(p.city));
    return list;
}

int findScenario(const ScenarioList& list, const std::string& id) {
    for (size_t i = 0; i < list.size(); ++i)
        if (id == list[i]->info().id || (!id.empty() && id == list[i]->info().alias)) return int(i);
    return -1;
}

void Scenario::start(FlyCamera& camera, Look&, bool&) const {
    // Mirando la plataforma con algo de altura, desde dentro de la plaza (a 7.5 del centro): el mundo infinito la deja libre, así que
    // no puede haber una esfera encima de la cámara.
    camera.pos = Vec3(11.5f, 4.0f, 3.4f);
    camera.yaw = 3.43f;
    camera.pitch = -0.22f;
}

// Postura del modelo del centro: de pie sobre la plataforma, girando despacio como en un
// escaparate, y escalado para que su lado largo mida 6.2.
static MeshInstance centerPose(const Vec3& bmin, const Vec3& bmax, float t, float top) {
    MeshInstance mi;
    const Vec3 size = bmax - bmin;
    mi.scale = 6.2f / std::max(size.x, size.z);
    mi.pivot = Vec3(0.5f * (bmin.x + bmax.x), bmin.y, 0.5f * (bmin.z + bmax.z));
    mi.pos = Vec3(0, top, 0);
    mi.yaw = 0.25f * t;
    mi.boundRadius = 0.5f * mi.scale * length(size);
    return mi;
}

void addCenterModel(BuildContext& ctx, float top) {
    const FrameInput& in = ctx.in;
    Xform m, pm;
    if (const MeshGPU* car = ctx.meshes.find("coche")) {
        const MeshInstance mi = centerPose(car->bmin, car->bmax, in.scene.ocean.time, top);
        meshTransform(mi, m);
        meshTransform(centerPose(car->bmin, car->bmax, in.prevScene.ocean.time, top), pm);
        for (MeshPart part : {MeshPart::Solid, MeshPart::Glass}) ctx.out.add(m, pm, kKindMesh, Vec3(1, 1, 1), 0.25f, 0, mi.boundRadius, kMatMesh, car, part);
    } else if (const MeshGPU* teapot = ctx.meshes.find("tetera"); teapot && in.scene.meshInst.mesh) {
        MeshInstance mi = in.scene.meshInst, pmi = in.prevScene.meshInst.mesh ? in.prevScene.meshInst : mi;
        mi.pos = pmi.pos = Vec3(0, top, 0);
        meshTransform(mi, m);
        meshTransform(pmi, pm);
        ctx.out.add(m, pm, kKindMesh, mi.albedo, mi.reflectivity, 0, mi.boundRadius, kMatPlain, teapot); // porcelana lisa
    }
}
