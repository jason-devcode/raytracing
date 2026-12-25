// La ciudad. Junta las manzanas que haya generadas (city_stream.h) y el tráfico (city_traffic.h), y de
// todo ello sólo pone en la escena lo que se nota: lo cercano entero, y lo demás según lo grande que se ve.
#include "city_stream.h"
#include "city_traffic.h"
#include "mesh_library.h"
#include "controls.h"
#include "scenario.h"
#include "scene_loader.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <thread>
#include <unordered_map>

namespace {

// Lo que identifica a una pieza de la ciudad: qué es y dónde está, en centímetros. No depende del orden en que se generan las manzanas
// ni de si la suya está detallada, así que vale de una sesión a otra.
ObjectId idOf(const CityItem& it) {
    const auto cm = [](float v) { return uint64_t(int64_t(std::lround(v * 100.0f))); };
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint64_t v : {uint64_t(it.mould) + 1, cm(it.m[0][3]), cm(it.m[1][3]), cm(it.m[2][3])}) {
        h = (h ^ v) * 0x9e3779b97f4a7c15ull;
        h ^= h >> 32;
    }
    return h | kProcedural;
}

class CityScenario final : public Scenario {
public:
    CityScenario(const std::string& folder, const std::string& carFile) : folder(folder), carFile(carFile) {
        lights.sunDir = normalize(Vec3(0.55f, 0.62f, 0.42f)); // el sol sin reloj
        lights.sun = Vec3(8.0f, 7.3f, 6.3f);
        lights.sunRadius = 0.0030f; // algo menor que el de verdad: con un rayo por píxel, la penumbra entre hojas era puro grano
    }
    const ScenarioInfo& info() const override {
        static const ScenarioInfo i = [] {
            ScenarioInfo i{"ciudad", "La ciudad"};
            i.shader = 5;
            i.program = RayProgram::City;
            i.dayNight = false;
            i.ocean = i.clock = i.cityLights = i.camera = true;
            i.fog = 6000;
            i.clouds = 0.30f; // un cielo de verano
            i.sunRadius = 0.0030f;
            i.maxSpeed = 80;
            return i;
        }();
        return i;
    }
    bool available() const override { return std::filesystem::exists(folder); }
    bool heavy() const override { return true; }
    const SceneLights* room() const override { return &lights; }
    bool outside(const Vec3&) const override { return true; }

    // No se lee de un archivo: sus moldes se modelan al entrar (y las piezas escaneadas, de su carpeta).
    bool load(SceneLoader& loader, std::string& err) override {
        const char* title = info().title;
        const auto t0 = std::chrono::steady_clock::now();
        const auto seconds = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
        CityCatalog made;
        CityMeshes parts;
        std::atomic<int> count{0}, done{0}, total{0};
        std::atomic<bool> finished{false}, compiled{false};
        bool ok = false, shader = false;
        std::string shaderErr;
        std::thread compiler([&] {
            shader = loader.prepareCityProgram(shaderErr);
            compiled = true;
        });
        std::thread worker([&] {
            ok = buildCityMoulds(folder, carFile, made, parts, count, err);
            if (ok) {
                std::vector<const Mesh*> all{&parts.materials};
                for (size_t i = 0; i < parts.meshes.size(); ++i)
                    if (parts.own[i]) all.push_back(&parts.meshes[i]);
                loader.meshes.decodeTextures(all, done, total);
            }
            finished = true;
        });
        while (!finished)
            loader.show(title, total ? 0.35f + 0.4f * float(done) / float(total) : 0.35f * std::min(1.0f, float(count) / 125.0f), total ? "Preparando texturas" : "Modelando edificios");
        worker.join();
        while (!compiled) loader.show(title, 0.76f, "Compilando el sombreado (sólo la primera vez)");
        compiler.join();
        err += shaderErr;
        std::printf("La ciudad: preparada en %.1f s\n", seconds());
        size_t triangles = 0;
        for (const Mesh& m : parts.meshes) triangles += m.triangleCount();
        if (!ok || !shader || !loader.meshes.fits(triangles, err)) return false;
        loader.show(title, 0.78f, "Subiendo a la tarjeta");
        MeshLibrary& lib = loader.meshes;
        lib.beginBatch();
        const int common = lib.add(parts.materials, err);
        ok = common >= 0;
        for (size_t i = 0; i < made.moulds.size() && ok; ++i) {
            CityMould& m = made.moulds[i];
            std::string name = "ciudad/" + m.name;
            for (int k = 2; lib.indexOf(name) >= 0; ++k) name = "ciudad/" + m.name + " " + std::to_string(k);
            m.mesh = parts.own[i] ? lib.add(parts.meshes[i], err, name) : lib.add(parts.meshes[i], err, name, &parts.materials, common);
            ok = m.mesh >= 0;
            if (i % 8 == 0) loader.show(title, 0.78f + 0.2f * float(i) / float(made.moulds.size()), "Subiendo a la tarjeta");
            parts.meshes[i] = Mesh(); // en cuanto está en la tarjeta, sobra
        }
        lib.endBatch();
        if (!ok) return false;
        reliefs = lib.firstMaterial(common) + int(parts.materials.materials().size()) - kCityReliefs;
        lights.roomHi = Vec3(0, float(reliefs), 0); // (sin habitación, ese hueco le dice al shader dónde están)
        catalog = std::move(made);
        std::printf("La ciudad: %zu moldes (%zu triángulos) en %.1f s\n", catalog.moulds.size(), triangles, seconds());
        return true;
    }
    void unload() override {
        baked.clear();
        stream.reset(); // espera a sus hilos
        catalog = {};
    }

    void start(FlyCamera& camera, Look& look, bool&) const override {
        // En el paseo marítimo, con los hoteles a un lado y las palmeras al otro.
        camera.pos = Vec3(-1.4f, 1.55f, 44.0f);
        camera.yaw = -1.85f;
        camera.pitch = 0.0f;
        camera.minY = 0.4f;
        camera.maxY = 600.0f;
        if (static bool first = true; first) { // de fábrica, por la mañana: el sol sale por el mar y da en las fachadas
            first = false;
            if (look.hour == Look{}.hour) look.hour = 10.4f;
        }
    }

    void grade(Look& l, bool night) const override {
        if (l.curve == 0) {
            l.curve = 4;
            l.exposure += night ? 0.15f : 0.72f; // la AgX sale más oscura que la ACES
        }
        l.vignette = std::max(l.vignette, 0.16f);
        l.glow *= night ? 1.5f : 0.8f; // de noche brillan las lámparas; de día, el sol ya basta
        l.grain = std::max(l.grain, 0.5f);
        if (night) l.autoExposure *= 0.35f; // la noche tiene que seguir siendo noche
    }

    void build(BuildContext& ctx) override {
        if (catalog.moulds.empty()) return;
        const FrameInput& in = ctx.in;
        const CityLook& look = in.look.city;
        const Vec3 cam = in.camera.pos;
        if (!stream || !look.sameCity(stream->plan().look())) {
            baked.clear();
            stream = std::make_unique<CityStream>(look, catalog);
            traffic = CityTraffic{};
            stream->finish(cam, look.reach);
        } else if (length(cam - lastCam) > 150) { // un salto, no un paseo: se espera
            stream->finish(cam, look.reach);
        }
        lastCam = cam;
        stream->update(cam, look.reach);
        bake(ctx);
        const bool lit = in.look.clock && in.night;
        CullRule rule{ViewCone(in.camera)};
        for (const Baked& b : baked) {
            const CityBlock& block = *b.block;
            const Vec3 mid = (block.lo + block.hi) * 0.5f;
            const float r = 0.5f * length(block.hi - block.lo), d = std::max(length(mid - cam) - r, 0.0f);
            rule.visible = d < 60 || rule.view.sees(mid, r);
            ctx.out.add(*b.big, &rule);
            if (d < 900) ctx.out.add(*b.green, &rule);
            if (block.detailed && (rule.visible || d < 80)) ctx.out.add(*b.small, &rule);
            if (lit && d < 420)
                for (const CityLamp& l : block.lamps) ctx.lights.push_back({l.p, l.radius, l.power * 7.0f, 0});
        }
        addGrass(cam, ctx.meshes, ctx.out);
        addTraffic(in, ctx.meshes, ctx.out, ctx.lights, lit);
    }

    std::optional<ObjectInfo> describe(ObjectId id) const override {
        for (const Baked& b : baked)
            for (const auto* list : {&b.block->big, &b.block->green, &b.block->small})
                for (const CityItem& it : *list) {
                    if (idOf(it) != id) continue;
                    ObjectInfo o;
                    o.name = catalog.moulds[size_t(it.mould)].name;
                    if (library) o.mesh = library->nameOf(catalog.moulds[size_t(it.mould)].mesh);
                    std::memcpy(o.world, it.m, sizeof(Xform));
                    o.tint = it.tint;
                    return o;
                }
        return std::nullopt;
    }

    bool panel(Look& look) override;

private:
    // Una manzana, con sus objetos ya en la tarjeta: en cada fotograma sólo se elige cuáles se notan.
    struct Baked {
        std::shared_ptr<const CityBlock> block;
        std::unique_ptr<InstanceBatch> big, green, small;
        std::vector<const CityItem*> lawns; // las piezas de césped, para plantar briznas
    };

    // Pone al día los lotes: los de las manzanas que siguen se conservan; los de las nuevas se preparan repartidos entre los hilos.
    void bake(BuildContext& ctx) {
        library = &ctx.meshes;
        if (bakedStream == stream->version() && bakedHidden == ctx.hiddenVersion && !baked.empty()) return;
        std::unordered_map<const CityBlock*, Baked> old;
        if (bakedHidden == ctx.hiddenVersion)
            for (Baked& b : baked) old.emplace(b.block.get(), std::move(b));
        bakedStream = stream->version();
        bakedHidden = ctx.hiddenVersion;
        const auto& blocks = stream->blocks();
        baked.clear();
        baked.resize(blocks.size());
        std::vector<size_t> todo;
        for (size_t i = 0; i < blocks.size(); ++i)
            if (const auto it = old.find(blocks[i].get()); it != old.end()) baked[i] = std::move(it->second);
            else todo.push_back(i);
#pragma omp parallel for schedule(dynamic, 1) if (todo.size() > 4)
        for (size_t k = 0; k < todo.size(); ++k) {
            Baked& b = baked[todo[k]];
            b.block = blocks[todo[k]];
            const auto fill = [&](const std::vector<CityItem>& items) {
                auto batch = std::make_unique<InstanceBatch>(ctx.store);
                for (const CityItem& it : items) {
                    const ObjectId id = idOf(it);
                    if (!ctx.hidden.empty() && std::binary_search(ctx.hidden.begin(), ctx.hidden.end(), id)) continue;
                    if (const MeshGPU* mesh = ctx.meshes.get(catalog.moulds[size_t(it.mould)].mesh)) batch->addMesh(it.m, {kKindMesh, it.tint, 0, it.seed, it.radius, kMatMesh, mesh}, id);
                }
                return batch;
            };
            b.big = fill(b.block->big);
            b.green = fill(b.block->green);
            b.small = fill(b.block->small);
            for (const CityItem& it : b.block->big)
                if (const CityMould& w = catalog.moulds[size_t(it.mould)]; w.kind == CityKind::Unit && w.surface == 3) b.lawns.push_back(&it);
        }
    }

    static void addMould(const CityMould& w, const Xform& m, const Xform& prev, const Vec3& tint, uint32_t seed, float radius, const MeshLibrary& meshes, InstanceBuilder& out) {
        if (const MeshGPU* mesh = meshes.get(w.mesh)) out.addMesh(m, prev, {kKindMesh, tint, 0, seed, radius, kMatMesh, mesh});
    }

    // Las briznas del césped: sólo alrededor de los pies, a parches de un metro.
    void addGrass(const Vec3& cam, const MeshLibrary& meshes, InstanceBuilder& out) const {
        const int patch = catalog.pick(CityKind::GrassPatch, 0);
        constexpr float kReach = 24.0f;
        if (patch < 0 || cam.y > 20) return;
        for (const Baked& b : baked) {
            if (!b.block->detailed) continue;
            for (const CityItem* lawn : b.lawns) {
                const CityItem& it = *lawn;
                const float hx = 0.5f * it.m[0][0], hz = 0.5f * it.m[2][2], cx = it.m[0][3], cz = it.m[2][3];
                const int x0 = int(std::floor(std::max(cx - hx, cam.x - kReach))), x1 = int(std::ceil(std::min(cx + hx, cam.x + kReach)));
                const int z0 = int(std::floor(std::max(cz - hz, cam.z - kReach))), z1 = int(std::ceil(std::min(cz + hz, cam.z + kReach)));
                for (int z = z0; z < z1; ++z)
                    for (int x = x0; x < x1; ++x) {
                        const float px = std::clamp(float(x) + 0.5f, cx - hx + 0.5f, cx + hx - 0.5f), pz = std::clamp(float(z) + 0.5f, cz - hz + 0.5f, cz + hz - 0.5f);
                        const float d2 = (px - cam.x) * (px - cam.x) + (pz - cam.z) * (pz - cam.z);
                        if (d2 > kReach * kReach) continue;
                        const uint32_t s = hashU(uint32_t(x * 7919 + z * 104729));
                        const int turn = int(s & 3u); // cuartos de vuelta, para que encajen
                        const float c = turn == 0 ? 1.0f : turn == 2 ? -1.0f : 0.0f, n = turn == 1 ? 1.0f : turn == 3 ? -1.0f : 0.0f;
                        const float tall = (0.8f + 0.5f * hash01(s + 1)) * std::clamp(1.6f * (1 - std::sqrt(d2) / kReach), 0.05f, 1.0f); // se hunde en la lejanía
                        const Xform m = {{c, 0, n, px}, {0, tall, 0, it.m[1][3]}, {-n, 0, c, pz}};
                        addMould(catalog.moulds[size_t(patch)], m, m, Vec3(1, 1, 1), s, 0.7f, meshes, out);
                    }
            }
        }
    }

    void addTraffic(const FrameInput& in, const MeshLibrary& meshes, InstanceBuilder& out, std::vector<PointLight>& lights, bool lit) {
        const CityLook& look = in.look.city;
        const Vec3 cam = in.camera.pos;
        const float time = in.scene.ocean.time, dt = time - in.prevScene.ocean.time;
        const CityPlan& plan = stream->plan();
        traffic.update(plan, catalog, cam, time, dt, look.traffic);
        const int head = catalog.pick(CityKind::HeadLight, 0), tail = catalog.pick(CityKind::TailLight, 0), bulb = catalog.pick(CityKind::SignalLight, 0);
        // Una pieza pegada al coche, en sus coordenadas.
        const auto attach = [&](const CityTraffic::Car& c, int mould, const Vec3& at, const Vec3& color) {
            Xform a, b;
            for (const auto& [to, from] : {std::pair{&a, &c.now}, std::pair{&b, &c.before}}) {
                std::memcpy(*to, *from, sizeof(Xform));
                for (int k = 0; k < 3; ++k) (*to)[k][3] += (*from)[k][0] * at.x + (*from)[k][1] * at.y + (*from)[k][2] * at.z;
            }
            addMould(catalog.moulds[size_t(mould)], a, b, color, 0, 0.2f, meshes, out);
        };
        for (const CityTraffic::Car* c : traffic.cars()) {
            const CityMould& w = catalog.moulds[size_t(c->mould)];
            const float d = length(c->pos - cam);
            addMould(w, c->now, c->before, c->color, c->seed, 2.6f, meshes, out);
            if (d > 280 || head < 0 || tail < 0) continue;
            for (float side : {-1.0f, 1.0f}) {
                if (lit) attach(*c, head, Vec3(side * w.front.x, w.front.y, w.front.z), Vec3(1.0f, 0.93f, 0.80f) * 45.0f);
                if (lit || c->braking) attach(*c, tail, Vec3(side * w.rear.x, w.rear.y, w.rear.z), Vec3(1.0f, 0.035f, 0.02f) * (c->braking ? 16.0f : 4.0f));
            }
            if (lit && d < 110) {
                // Los dos faros, como un solo panel que mira adelante y un poco hacia abajo.
                PointLight l{c->pos + c->dir * (w.hi.z + 0.12f) + Vec3(0, w.front.y, 0), 0.10f, Vec3(1.0f, 0.90f, 0.76f) * 90.0f, 0};
                l.dir = normalize(c->dir - Vec3(0, 0.10f, 0));
                lights.push_back(l);
            }
        }
        if (bulb < 0) return;
        for (int i = std::max(0, plan.avenueAt(cam.x + 260)); i <= plan.avenueAt(cam.x - 260); ++i)
            for (int j = plan.streetAt(cam.z - 260); j <= plan.streetAt(cam.z + 260); ++j) {
                if (!plan.signalized(i, j)) continue;
                const float ax = plan.avenueX(i), sz = plan.streetZ(j), ah = plan.avenueHalf(i), sh = plan.streetHalf(j);
                // Los mismos sitios y giros que en Maker::roads().
                const struct { float x, z, yaw; bool avenue, there; } posts[] = {{ax + ah + 1.6f, sz - sh - 1.6f, 0, true, true}, {ax - ah - 1.6f, sz + sh + 1.6f, 3.14159265f, true, true},
                    {ax + ah + 1.6f, sz + sh + 1.6f, -1.5707963f, false, i > 0}, {ax - ah - 1.6f, sz - sh - 1.6f, 1.5707963f, false, true}};
                for (const auto& p : posts) {
                    if (!p.there) continue;
                    const SignalColor color = CityTraffic::signal(i, j, p.avenue, time);
                    const float up = color == SignalColor::Red ? 0.33f : color == SignalColor::Yellow ? 0.0f : -0.33f;
                    const Vec3 tint = color == SignalColor::Red ? Vec3(1.0f, 0.03f, 0.02f) : color == SignalColor::Yellow ? Vec3(1.0f, 0.45f, 0.02f) : Vec3(0.03f, 1.0f, 0.42f);
                    const float c = std::cos(p.yaw), s = std::sin(p.yaw);
                    for (float x : {-3.4f, -5.8f}) {
                        const Vec3 at(p.x + c * x + s * 0.16f, 0.15f + 5.55f + up, p.z - s * x + c * 0.16f);
                        const Xform m = {{c, 0, s, at.x}, {0, 1, 0, at.y}, {-s, 0, c, at.z}};
                        addMould(catalog.moulds[size_t(bulb)], m, m, tint * (lit ? 9.0f : 16.0f), 0, 0.12f, meshes, out);
                    }
                }
            }
    }

    std::string folder, carFile;
    SceneLights lights;
    int reliefs = 0; // el primero de los materiales con altura
    CityCatalog catalog;
    const MeshLibrary* library = nullptr;
    std::unique_ptr<CityStream> stream;
    std::vector<Baked> baked;
    int bakedStream = -1;
    uint32_t bakedHidden = 0;
    CityTraffic traffic;
    Vec3 lastCam{1e9f, 0, 0};
};

// Lo que obliga a generarla de nuevo se aplica al soltar, no a cada paso del deslizador.
bool CityScenario::panel(Look& look) {
    if (!ImGui::CollapsingHeader("Ciudad", ImGuiTreeNodeFlags_DefaultOpen)) return false;
    CityLook& c = look.city;
    const CityLook made;
    static CityLook draft;
    static bool editing = false;
    if (!editing) draft = c;
    bool done = false, active = false, again = false;
    const auto part = [&](bool) { // (el control que se acaba de dibujar)
        active |= ImGui::IsItemActive();
        done |= ImGui::IsItemDeactivatedAfterEdit();
    };
    part(ImGui::InputInt("Semilla", &draft.seed));
    ImGui::SetItemTooltip("Cada número es otra ciudad: calles, edificios y todo lo que hay en ellas");
    if (ImGui::Button("Otra ciudad")) {
        draft.seed = int(hashU(uint32_t(draft.seed) + 1u) % 100000u);
        done = true;
    }
    part(ImGui::SliderFloat("Vegetación", &draft.vegetation, 0.0f, 2.5f, "x %.2f"));
    part(ImGui::SliderFloat("Mobiliario", &draft.furniture, 0.0f, 2.5f, "x %.2f"));
    part(ImGui::SliderFloat("Aparcados", &draft.parked, 0.0f, 1.0f, "%.2f"));
    part(ImGui::SliderFloat("Altura del centro", &draft.height, 0.0f, 2.0f, "x %.2f"));
    if (done) {
        const CityLook live = c;
        c = draft;
        c.reach = live.reach;
        c.traffic = live.traffic;
        c.wet = live.wet;
        again = true;
    }
    editing = active;
    slider("Tráfico", &c.traffic, 0.0f, 3.0f, made.traffic, "x %.2f");
    slider("Suelo mojado", &c.wet, 0.0f, 1.0f, made.wet);
    slider("Alcance", &c.reach, 400.0f, 3000.0f, made.reach, "%.0f m");
    return again;
}

} // namespace

std::unique_ptr<Scenario> makeCityScenario(const std::string& folder, const std::string& carFile) { return std::make_unique<CityScenario>(folder, carFile); }
