// Escenario 2: un interior hecho en Blender (el garaje con el Bugatti), exportado con
// gpu/tools/export_blend.py. La geometría es una sola malla quieta; las luces son sus emisores
// (tubos, paneles), que ilumina la variante de interior del shader (shaders/rt/interior.glsl).
#include "mesh_library.h"
#include "scenario.h"

#include <cstdio>
#include <fstream>
#include <sstream>

namespace {

class InteriorScenario final : public Scenario {
public:
    explicit InteriorScenario(bool garden) : garden(garden) {}
    bool sky() const override { return garden; }
    void build(const FrameInput&, const SceneAssets& assets, InstanceBuilder& out, std::vector<PointLight>&) override {
        if (!assets.interior) return;
        const MeshGPU& mesh = *assets.interior;
        const Xform m = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
        for (MeshPart part : {MeshPart::Solid, MeshPart::Cutout, MeshPart::Glass})
            out.add(m, m, kKindMesh, Vec3(1, 1, 1), 0, 0, 0.5f * length(mesh.bmax - mesh.bmin), kMatMesh, &mesh, part);
        if (!assets.room) return;
        for (const SceneLights::Copy& c : assets.room->copies) {
            const MeshGPU* mould = size_t(c.mould) < assets.moulds.size() ? assets.moulds[size_t(c.mould)] : nullptr;
            if (!mould) continue;
            for (MeshPart part : {MeshPart::Solid, MeshPart::Cutout, MeshPart::Glass})
                out.add(c.m, c.m, kKindMesh, Vec3(1, 1, 1), 0, uint32_t(out.size()), length(mould->bmax - mould->bmin), kMatMesh, mould, part);
        }
    }
    bool interior() const override { return true; }

private:
    bool garden;
};

} // namespace

std::unique_ptr<Scenario> makeInteriorScenario(bool garden) { return std::make_unique<InteriorScenario>(garden); }

void SceneLights::loadCopies(const std::string& path) {
    std::ifstream f(path);
    std::string line, kind;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        if (!(in >> kind)) continue;
        if (kind == "molde") {
            in >> kind;
            moulds.push_back(kind);
        } else if (kind == "copia") {
            Copy c;
            in >> c.mould;
            for (auto& row : c.m)
                for (float& v : row) in >> v;
            if (in) copies.push_back(c);
        }
    }
}

bool SceneLights::load(const std::string& path, std::string& error) {
    std::ifstream f(path);
    if (!f) {
        error = "No se pudo abrir " + path;
        return false;
    }
    std::string line, kind;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        if (!(in >> kind)) continue;
        if (kind == "emisor" && emitters.size() < size_t(kMaxEmitters)) {
            Vec3 a, b, c, d;
            float r, lamp = 0;
            if (!(in >> a.x >> a.y >> a.z >> b.x >> b.y >> b.z >> r >> c.x >> c.y >> c.z >> d.x >> d.y >> d.z)) {
                error = "Línea mal formada en " + path + ": " + line;
                return false;
            }
            in >> lamp; // (los ficheros antiguos no lo traen)
            EmitterGPU e;
            put(e.a, a, r);
            put(e.b, b, dot(d, d) > 0 ? (lamp > 1.5f ? 3.0f : 1.0f) : lamp > 0 ? 2.0f : 0.0f);
            const float len = length(b - a);
            put(e.color, c, 2.0f * r * len * dot(c, Vec3(0.2126f, 0.7152f, 0.0722f)));
            put(e.dir, d, 0.25f * len * len);
            emitters.push_back(e);
        } else if (kind == "sol") {
            in >> sunDir.x >> sunDir.y >> sunDir.z >> sun.x >> sun.y >> sun.z >> sunRadius;
        } else if (kind == "habitacion") {
            hasRoom = bool(in >> roomLo.x >> roomLo.y >> roomLo.z >> roomHi.x >> roomHi.y >> roomHi.z);
        } else if (kind == "ambiente") {
            in >> ambient.x >> ambient.y >> ambient.z;
        } else if (kind == "camara") {
            hasCamera = bool(in >> camPos.x >> camPos.y >> camPos.z >> camDir.x >> camDir.y >> camDir.z >> camFov);
        }
    }
    return true;
}
