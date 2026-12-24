// Los interiores hechos en Blender (el garaje con el Bugatti y el estudio con su jardín), exportados con
// gpu/tools/export_blend.py. La geometría es una sola malla quieta; las luces son sus emisores
// (tubos, paneles), que ilumina la variante de interior del shader (shaders/rt/interior.glsl).
#include "mesh_library.h"
#include "scenario.h"
#include "scene_loader.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace {

// Guirnaldas de bombillas sobre la terraza: de la fachada a tres postes, colgando un poco.
constexpr int kStrands = 3, kBulbs = 9;
Vec3 bulbAt(int strand, float t) { // t: 0 en la fachada, 1 en el poste
    const float z = 4.9f - 4.55f * float(strand);
    return Vec3(-3.50f - 4.95f * t, 2.98f - 0.18f * t - 1.7f * t * (1 - t), z - 0.25f * t);
}
const Vec3 kBulbColor(1.0f, 0.62f, 0.28f);

// Las lámparas del estudio (la del techo, el farol de la mesa y las guirnaldas de la terraza), como emisores.
void addStudyLamps(std::vector<EmitterGPU>& out) {
    const auto lamp = [&](const Vec3& p, float r, const Vec3& radiance) { out.push_back(bulbEmitter(p, r, radiance)); };
    lamp(Vec3(0.15f, 2.37f, -0.25f), 0.20f, Vec3(1.0f, 0.70f, 0.40f) * 115.0f);
    lamp(Vec3(-6.42f, 0.88f, -2.40f), 0.05f, Vec3(1.0f, 0.55f, 0.20f) * 420.0f);
    for (int s = 0; s < kStrands; ++s)
        for (int k = 0; k < kBulbs; ++k)
            lamp(bulbAt(s, (float(k) + 0.5f) / kBulbs) - Vec3(0, 0.075f, 0), 0.05f, kBulbColor * 330.0f);
}

class InteriorScenario : public Scenario {
public:
    explicit InteriorScenario(const std::string& file) : file(file) {}
    bool available() const override { return std::filesystem::exists(file); }
    bool heavy() const override { return true; }
    bool load(SceneLoader& loader, std::string& error) override {
        lights = {};
        lights.loadCopies(std::filesystem::path(file).replace_extension(".copias").string());
        if (!lights.load(std::filesystem::path(file).replace_extension(".luces").string(), error)) return false;
        prepareLights(lights);
        return loader.model(file, info().title, lights.moulds, [&](const Mesh& mesh, const std::vector<Mesh>& parts) {
            mouldMesh.clear();
            for (size_t i = 0; i < parts.size(); ++i) mouldMesh.push_back(loader.meshes.add(parts[i], error, std::string(info().id) + "/" + lights.moulds[i]));
            return loader.meshes.add(mesh, error, info().id) >= 0;
        }, error);
    }
    void unload() override { fixed.reset(); }
    void start(FlyCamera& camera, Look& look, bool& night) const override {
        Scenario::start(camera, look, night);
        camera = FlyCamera{};
        camera.minY = 0.2f;
        if (!lights.hasCamera) return;
        camera.pos = lights.camPos;
        camera.lookToward(lights.camDir);
        camera.fov = lights.camFov;
    }
    const SceneLights* room() const override { return &lights; }
    void build(BuildContext& ctx) override {
        const MeshGPU* mesh = ctx.meshes.find(info().id);
        if (!mesh) return;
        addMoving(ctx);
        if (!fixed) {
            fixed = std::make_unique<InstanceBatch>(ctx.store);
            ObjectLook look;
            look.boundRadius = 0.5f * length(mesh->bmax - mesh->bmin);
            look.mesh = mesh;
            fixed->addMesh(kIdentity, look);
            const uint32_t before = uint32_t(ctx.out.size());
            for (const SceneLights::Copy& c : lights.copies) {
                look.mesh = size_t(c.mould) < mouldMesh.size() ? ctx.meshes.get(mouldMesh[size_t(c.mould)]) : nullptr;
                if (!look.mesh) continue;
                look.boundRadius = length(look.mesh->bmax - look.mesh->bmin);
                for (MeshPart part : kAllParts) {
                    look.part = part;
                    look.seed = before + uint32_t(fixed->size());
                    fixed->add(c.m, look);
                }
            }
        }
        ctx.out.add(*fixed);
    }

protected:
    virtual void prepareLights(SceneLights&) {}
    virtual void addMoving(BuildContext&) {}
    SceneLights lights;

private:
    std::string file;
    std::vector<int> mouldMesh;
    std::unique_ptr<InstanceBatch> fixed;
};

class GarageScenario final : public InteriorScenario {
public:
    using InteriorScenario::InteriorScenario;
    const ScenarioInfo& info() const override {
        static const ScenarioInfo i = [] {
            ScenarioInfo i{"garaje", "El garaje", "interior"};
            i.shader = 2;
            i.program = RayProgram::Interior;
            i.sky = i.dayNight = false;
            return i;
        }();
        return i;
    }
};

class StudyScenario final : public InteriorScenario {
public:
    using InteriorScenario::InteriorScenario;
    const ScenarioInfo& info() const override {
        static const ScenarioInfo i = [] {
            ScenarioInfo i{"estudio", "El estudio"};
            i.shader = 4;
            i.program = RayProgram::Interior;
            i.dayNight = false;
            i.clock = true;
            i.sunRadius = 0.0047f;
            return i;
        }();
        return i;
    }
    bool outside(const Vec3& p) const override { return !lights.inside(p); }

protected:
    void prepareLights(SceneLights& l) override {
        l.nightFrom = l.emitters.size();
        if (!l.hasRoom) return;
        addStudyLamps(l.emitters);
        l.nightGlass = "modern_ceiling_lamp_01_glass";
    }
    void addMoving(BuildContext& ctx) override { addStringLights(ctx.in, ctx.out); }

private:
    static void addStringLights(const FrameInput& in, InstanceBuilder& out) {
        Xform m;
        const Vec3 black(0.018f, 0.017f, 0.016f);
        const bool on = in.night && in.look.clock;
        for (int s = 0; s < kStrands; ++s) {
            const Vec3 end = bulbAt(s, 1);
            boxTransform(Vec3(end.x, 0.5f * end.y, end.z), Vec3(0.032f, 0.5f * end.y + 0.06f, 0.032f), m);
            out.add(m, m, kKindBox, black, 0, 0, 1.5f, kMatPlain, nullptr);
            const int pieces = 40;
            for (int k = 0; k < pieces; ++k) { // el cable, a tramos
                const Vec3 a = bulbAt(s, float(k) / pieces), b = bulbAt(s, float(k + 1) / pieces), c = (a + b) * 0.5f, d = (b - a) * 0.52f;
                const Xform w = {{d.x, 0, 0, c.x}, {d.y, 0.004f, 0, c.y}, {d.z, 0, 0.004f, c.z}};
                out.add(w, w, kKindBox, black, 0, 0, 0.1f, kMatPlain, nullptr);
            }
            for (int k = 0; k < kBulbs; ++k) {
                const Vec3 p = bulbAt(s, (float(k) + 0.5f) / kBulbs) - Vec3(0, 0.075f, 0);
                boxTransform(p + Vec3(0, 0.052f, 0), Vec3(0.013f, 0.026f, 0.013f), m);
                out.add(m, m, kKindBox, black, 0, 0, 0.05f, kMatPlain, nullptr);
                sphereTransform(Sphere{p, 0.034f, Vec3(0, 0, 0), 0}, m);
                if (on) out.add(m, m, kKindBulb, kBulbColor * 60.0f, 0, 0, 0.034f, kMatPlain, nullptr);
                else out.add(m, m, kKindSphere, Vec3(0.62f, 0.60f, 0.55f), 0, 0, 0.034f, kMatPlain, nullptr);
            }
        }
    }
};

} // namespace

std::unique_ptr<Scenario> makeGarageScenario(const std::string& file) { return std::make_unique<GarageScenario>(file); }
std::unique_ptr<Scenario> makeStudyScenario(const std::string& file) { return std::make_unique<StudyScenario>(file); }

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
