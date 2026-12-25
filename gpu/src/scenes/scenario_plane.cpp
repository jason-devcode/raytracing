// Un plano infinito y nada más: el banco de pruebas de los materiales que se calculan donde da el rayo (shaders/material.comp), al lado de
// los que salen de una foto.
#include "controls.h"
#include "mesh_library.h"
#include "scenario.h"
#include "scene_loader.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>

namespace {

std::vector<uint8_t> readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

class PlaneScenario final : public Scenario {
public:
    explicit PlaneScenario(const std::string& folder) : folder(folder + "/asphalt_02") {}
    const ScenarioInfo& info() const override {
        static const ScenarioInfo i = [] {
            ScenarioInfo i{"plano", "Plano de materiales"};
            i.shader = 6;
            i.program = RayProgram::Material;
            i.dayNight = false;
            i.clock = i.camera = true;
            i.clouds = 0.30f;
            i.maxSpeed = 6;
            return i;
        }();
        return i;
    }
    bool heavy() const override { return true; }
    // Sólo hace falta la foto con la que se compara; sin ella, queda el procedural.
    bool load(SceneLoader& loader, std::string& error) override {
        photo = -1;
        if (!std::filesystem::exists(folder)) return true;
        Mesh::Material m;
        m.name = "asfalto (foto)";
        m.kd = Vec3(1, 1, 1);
        m.pbr = true;
        m.textureData = readFile(folder + "/Diffuse.jpg");
        m.normalTextureData = readFile(folder + "/nor_gl.jpg");
        m.roughTextureData = readFile(folder + "/arm.jpg");
        m.emissiveTextureData = readFile(folder + "/Displacement.jpg"); // la altura (ver rt/relief.glsl)
        Mesh holder; // una malla que sólo lleva el material: el plano lo pone el shader
        holder.gpuOnly = true;
        holder.setParts({Vec3(0, 0, 0), Vec3(1, 0, 0), Vec3(0, 0, 1)}, {0, 1, 2}, {Vec3(0, 1, 0), Vec3(0, 1, 0), Vec3(0, 1, 0)}, {0, 0, 1, 0, 0, 1}, {0}, {m});
        std::atomic<int> done{0}, total{0};
        std::atomic<bool> finished{false};
        std::thread worker([&] {
            loader.meshes.decodeTextures({&holder}, done, total);
            finished = true;
        });
        while (!finished) loader.show(info().title, total ? 0.9f * float(done) / float(total) : 0.0f, "Preparando la foto");
        worker.join();
        const int mesh = loader.meshes.add(holder, error, "plano/foto");
        if (mesh >= 0) photo = loader.meshes.firstMaterial(mesh);
        return mesh >= 0;
    }
    void start(FlyCamera& camera, Look& look, bool&) const override {
        camera.pos = Vec3(0, 1.65f, 0);
        camera.yaw = 0.6f;
        camera.pitch = -0.55f;
        camera.minY = 0.008f; // casi a ras: aquí se viene a mirar de cerca
        camera.speed = 0.8f;
        look.hour = 9.5f;
    }
    void grade(Look& l, bool) const override {
        if (l.curve == 0) l.curve = 4;
        l.grain = std::max(l.grain, 0.5f);
    }
    void shaderParams(const Look& look, float lo[4], float hi[4]) const override {
        const PlaneLook& p = look.plane;
        lo[0] = float(photo < 0 ? int(PlaneLook::Procedural) : p.mode);
        lo[1] = float(p.seed);
        lo[2] = p.wear;
        lo[3] = p.cracks;
        hi[0] = p.dirt;
        hi[1] = float(std::max(photo, 0));
        hi[2] = p.relief;
        hi[3] = p.tiles && p.mode == PlaneLook::Mixed ? 1.0f : 0.0f;
    }
    void build(BuildContext&) override {}
    bool panel(Look& look) override {
        if (!ImGui::CollapsingHeader("Material", ImGuiTreeNodeFlags_DefaultOpen)) return false;
        PlaneLook& p = look.plane;
        const PlaneLook base;
        ImGui::BeginDisabled(photo < 0);
        const bool again = ImGui::Combo("Asfalto", &p.mode, "De foto\0Calculado\0Mezcla\0Los tres\0");
        ImGui::EndDisabled();
        ImGui::InputInt("Semilla", &p.seed);
        slider("Desgaste", &p.wear, 0, 1, base.wear);
        slider("Grietas", &p.cracks, 0, 1, base.cracks);
        slider("Suciedad", &p.dirt, 0, 1, base.dirt);
        slider("Relieve", &p.relief, 0, 2, base.relief);
        ImGui::BeginDisabled(p.mode != PlaneLook::Mixed);
        ImGui::Checkbox("Ver el mosaico", &p.tiles);
        ImGui::EndDisabled();
        return again;
    }

private:
    std::string folder;
    int photo = -1; // su número de material
};

} // namespace

std::unique_ptr<Scenario> makePlaneScenario(const std::string& folder) { return std::make_unique<PlaneScenario>(folder); }
