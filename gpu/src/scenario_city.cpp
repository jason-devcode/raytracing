// Escenario 5: la ciudad. Junta las manzanas que haya generadas (city_stream.h) y el tráfico (city_traffic.h), y de
// todo ello sólo pone en la escena lo que se nota: lo cercano entero, y lo demás según lo grande que se ve.
#include "city_stream.h"
#include "city_traffic.h"
#include "mesh_library.h"
#include "scenario.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

class CityScenario final : public Scenario {
public:
    bool interior() const override { return true; }
    bool sky() const override { return true; }
    float fogDistance(const FrameInput&) const override { return 6000; }

    void build(const FrameInput& in, const SceneAssets& assets, InstanceBuilder& out, std::vector<PointLight>& lights) override {
        if (!assets.city || !assets.library) return;
        const CityLook& look = in.look.city;
        const Vec3 cam = in.camera.pos;
        if (!stream || catalog != assets.city || !look.sameCity(stream->plan().look())) {
            stream.reset();
            catalog = assets.city;
            stream = std::make_unique<CityStream>(look, *catalog);
            traffic = CityTraffic{};
            stream->finish(cam, look.reach);
        } else if (length(cam - lastCam) > 150) { // un salto, no un paseo: se espera
            stream->finish(cam, look.reach);
        }
        lastCam = cam;
        stream->update(cam, look.reach);
        const bool lit = in.look.clock && in.night;
        const View view(in.camera);
        for (const auto& block : stream->blocks()) {
            const Vec3 mid = (block->lo + block->hi) * 0.5f;
            const float r = 0.5f * length(block->hi - block->lo), d = std::max(length(mid - cam) - r, 0.0f);
            const bool seen = d < 60 || view.sees(mid, r);
            addAll(block->big, seen, cam, view, assets, out);
            if (d < 900) addAll(block->green, seen, cam, view, assets, out);
            if (block->detailed && (seen || d < 80)) addAll(block->small, seen, cam, view, assets, out);
            if (lit && d < 420)
                for (const CityLamp& l : block->lamps) lights.push_back({l.p, l.radius, l.power * 7.0f, 0});
        }
        addGrass(cam, assets, out);
        addTraffic(in, assets, out, lights, lit);
    }

private:
    // El cono que ve la cámara, para saber si algo cae dentro.
    struct View {
        Vec3 pos, dir;
        float sine, cosine;
        explicit View(const Camera& c) : pos(c.pos), dir(c.forward) {
            const float t = c.tanHalfFovY * std::sqrt(1 + c.aspect * c.aspect);
            cosine = 1 / std::sqrt(1 + t * t);
            sine = t * cosine;
        }
        bool sees(const Vec3& p, float r) const {
            const Vec3 v = p - pos;
            const float along = dot(v, dir), side = std::sqrt(std::max(dot(v, v) - along * along, 0.0f));
            return cosine * side - sine * along < r;
        }
    };

    static void addMould(const CityMould& w, const Xform& m, const Xform& prev, const Vec3& tint, uint32_t seed, float radius, const SceneAssets& assets, InstanceBuilder& out) {
        const MeshGPU* mesh = assets.library->get(w.mesh);
        if (!mesh) return;
        for (MeshPart part : {MeshPart::Solid, MeshPart::Cutout, MeshPart::Glass}) out.add(m, prev, kKindMesh, tint, 0, seed, radius, kMatMesh, mesh, part);
    }

    static void addAll(const std::vector<CityItem>& items, bool seen, const Vec3& cam, const View& view, const SceneAssets& assets, InstanceBuilder& out) {
        for (const CityItem& it : items) {
            const Vec3 v = it.center - cam;
            const float d2 = dot(v, v), r = it.radius;
            // Lo que no se ve sigue contando para los reflejos y las sombras, pero con menos detalle.
            const float small = seen && view.sees(it.center, r) ? 0.0014f : d2 < 3600 ? 0.004f : 0.016f;
            if (r * r < small * small * d2) continue;
            addMould(assets.city->moulds[size_t(it.mould)], it.m, it.m, it.tint, it.seed, r, assets, out);
        }
    }

    // Las briznas del césped: sólo alrededor de los pies, a parches de un metro.
    void addGrass(const Vec3& cam, const SceneAssets& assets, InstanceBuilder& out) const {
        const int patch = catalog->pick(CityKind::GrassPatch, 0);
        constexpr float kReach = 24.0f;
        if (patch < 0 || cam.y > 20) return;
        for (const auto& block : stream->blocks()) {
            if (!block->detailed) continue;
            for (const CityItem& it : block->big) {
                const CityMould& w = catalog->moulds[size_t(it.mould)];
                if (w.kind != CityKind::Unit || w.surface != 3) continue;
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
                        addMould(catalog->moulds[size_t(patch)], m, m, Vec3(1, 1, 1), s, 0.7f, assets, out);
                    }
            }
        }
    }

    void addTraffic(const FrameInput& in, const SceneAssets& assets, InstanceBuilder& out, std::vector<PointLight>& lights, bool lit) {
        const CityLook& look = in.look.city;
        const Vec3 cam = in.camera.pos;
        const float time = in.scene.ocean.time, dt = time - in.prevScene.ocean.time;
        const CityPlan& plan = stream->plan();
        traffic.update(plan, *catalog, cam, time, dt, look.traffic);
        const int head = catalog->pick(CityKind::HeadLight, 0), tail = catalog->pick(CityKind::TailLight, 0), bulb = catalog->pick(CityKind::SignalLight, 0);
        // Una pieza pegada al coche, en sus coordenadas.
        const auto attach = [&](const CityTraffic::Car& c, int mould, const Vec3& at, const Vec3& color) {
            Xform a, b;
            for (const auto& [to, from] : {std::pair{&a, &c.now}, std::pair{&b, &c.before}}) {
                std::memcpy(*to, *from, sizeof(Xform));
                for (int k = 0; k < 3; ++k) (*to)[k][3] += (*from)[k][0] * at.x + (*from)[k][1] * at.y + (*from)[k][2] * at.z;
            }
            addMould(catalog->moulds[size_t(mould)], a, b, color, 0, 0.2f, assets, out);
        };
        for (const CityTraffic::Car* c : traffic.cars()) {
            const CityMould& w = catalog->moulds[size_t(c->mould)];
            const float d = length(c->pos - cam);
            addMould(w, c->now, c->before, c->color, c->seed, 2.6f, assets, out);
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
                        addMould(catalog->moulds[size_t(bulb)], m, m, tint * (lit ? 9.0f : 16.0f), 0, 0.12f, assets, out);
                    }
                }
            }
    }

    const CityCatalog* catalog = nullptr;
    std::unique_ptr<CityStream> stream;
    CityTraffic traffic;
    Vec3 lastCam{1e9f, 0, 0};
};

} // namespace

std::unique_ptr<Scenario> makeCityScenario() { return std::make_unique<CityScenario>(); }
