// Un valle de pasto al estilo "Frutiger Aero" (la estética de los fondos de
// escritorio de mediados de los 2000): prado verde vivo, cielo azul con nubes, y cosas de cristal
// brillante: burbujas iridiscentes flotando, racimos de cristales aguamarina en las laderas,
// gotas de vidrio de colores y el coche sobre una plataforma blanca con cuatro pilares de
// cristal. De noche, orbes de luz alrededor.
//
// El suelo (el campo de alturas) lo traza el shader (shaders/rt/valley.glsl); aquí van los
// objetos y el pasto de cerca, que son instancias de parches de briznas.
#include "grass_field.h"
#include "mesh_library.h"
#include "scenario.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kValleyTop = 0.5f, kValleyBottom = -0.3f, kValleyHalf = 6.0f; // la plataforma

// Altura del terreno: llano en el centro (donde va la plataforma) y colinas alrededor. La
// misma fórmula que valleyHeight() del shader (allí se traza; aquí, para posar cosas encima).
float valleyHeight(float x, float z) {
    auto smooth = [](float a, float b, float v) {
        float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    const float r = std::sqrt(x * x + z * z);
    const float rim = smooth(14.0f, 70.0f, r);
    const float hills = 5.0f + 3.0f * std::sin(x * 0.035f + 0.7f) * std::sin(z * 0.029f + 1.9f);
    const float roll = 0.45f * std::sin(x * 0.11f + 0.3f) * std::sin(z * 0.09f + 1.1f);
    return rim * hills + smooth(8.0f, 20.0f, r) * (roll + 0.45f);
}

// Orbes de luz que giran despacio alrededor de la plataforma (sólo de noche).
std::vector<PointLight> valleyLights(float t) {
    std::vector<PointLight> L;
    const Vec3 colors[3] = {Vec3(0.4f, 0.9f, 1.0f), Vec3(0.9f, 0.95f, 1.0f), Vec3(0.5f, 1.0f, 0.6f)};
    for (int i = 0; i < 6; ++i) {
        float a = float(i) * 1.0472f + 0.12f * t;
        float y = 2.6f + 0.4f * std::sin(0.9f * t + float(i) * 1.7f);
        L.push_back({Vec3(std::cos(a) * 8.5f, y, std::sin(a) * 8.5f), 0.18f, colors[i % 3] * 4.0f, 14.0f});
    }
    return L;
}

class ValleyScenario : public Scenario {
public:
    const ScenarioInfo& info() const override {
        static const ScenarioInfo i = [] {
            ScenarioInfo i{"valle", "El valle"};
            i.shader = 1;
            i.fog = 260; // lejos, para que el prado llegue hasta el horizonte
            return i;
        }();
        return i;
    }
    void build(BuildContext& ctx) override {
        if (!fixed) { // lo que no se mueve, una sola vez
            fixed = std::make_unique<InstanceBatch>(ctx.store);
            const MeshGPU* crystal = ctx.meshes.find("cristal");
            addPlatform(crystal, *fixed);
            addCrystals(crystal, *fixed);
        }
        ctx.out.add(*fixed);
        addBubbles(ctx.in, ctx.out);
        addDroplets(ctx.in, ctx.out);
        addOrbs(ctx.in, ctx.out, ctx.lights);
        grass.build(ctx.in, ctx.meshes, ctx.out);
        addCenterModel(ctx, kValleyTop);
    }

private:
    std::unique_ptr<InstanceBatch> fixed;

    // Plataforma blanca brillante, hundida un poco en el prado, con cuatro cristales de cuarzo en
    // las esquinas. kMatCrystal = cristal sólido (refracta, ver el shader), con la máscara 0x04
    // del cristal: no hace sombra.
    void addPlatform(const MeshGPU* crystal, InstanceBatch& out) {
        float m[3][4];
        boxTransform(Vec3(0, 0.5f * (kValleyTop + kValleyBottom), 0),
                     Vec3(kValleyHalf, 0.5f * (kValleyTop - kValleyBottom), kValleyHalf), m);
        out.add(m, {kKindBox, Vec3(0.92f, 0.93f, 0.95f), 0.12f, 0, 1e6f, kMatPlain});
        for (int i = 0; crystal && i < 4; ++i) {
            const float sx = (i & 1) ? 1.0f : -1.0f, sz = (i & 2) ? 1.0f : -1.0f;
            rotatedBox(Vec3(sx * 5.1f, kValleyTop + 1.4f, sz * 5.1f), Vec3(0.38f, 1.4f, 0.38f), 0.3f * float(i), 0.0f, m);
            out.add(m, {kKindMesh, Vec3(1, 1, 1), 0, 0xA0u + uint32_t(i), 1.5f, kMatCrystal, crystal, MeshPart::Solid, true});
        }
    }

    // Racimos de cristales en las laderas: 3 por racimo, inclinados en distintas direcciones.
    void addCrystals(const MeshGPU* crystal, InstanceBatch& out) {
        if (!crystal) return;
        float m[3][4];
        for (int c = 0; c < 12; ++c) {
            const uint32_t k = 0x5000u + uint32_t(c) * 16u;
            const float r = 18.0f + hash01(k) * 26.0f, a = hash01(k + 1) * 6.2831853f;
            const float cx = std::cos(a) * r, cz = std::sin(a) * r;
            for (int j = 0; j < 3; ++j) {
                const uint32_t kj = k + 2 + uint32_t(j) * 4;
                const float ox = (hash01(kj) - 0.5f) * 1.6f, oz = (hash01(kj + 1) - 0.5f) * 1.6f;
                const float hy = 0.9f + hash01(kj + 2) * 1.6f, w = 0.3f + 0.25f * hash01(kj + 3);
                const float ground = valleyHeight(cx + ox, cz + oz);
                rotatedBox(Vec3(cx + ox, ground + hy * 0.75f, cz + oz), Vec3(w, hy, w), hash01(kj + 5) * 6.28f,
                           (hash01(kj + 6) - 0.5f) * 0.9f, m);
                out.add(m, {kKindMesh, Vec3(1, 1, 1), 0, kj, hy * 1.2f, kMatCrystal, crystal, MeshPart::Solid, true});
            }
        }
    }

    // Burbujas de jabón de todos los tamaños flotando a todas las alturas (más abajo que
    // arriba, y más pequeñas que grandes), que suben y bajan despacio.
    void addBubbles(const FrameInput& in, InstanceBuilder& out) {
        const float t = in.scene.ocean.time, pt = in.prevScene.ocean.time;
        float m[3][4], pm[3][4];
        for (int b = 0; b < 55; ++b) {
            const uint32_t k = 0x9000u + uint32_t(b) * 8u;
            const float sz = hash01(k + 2), hgt = hash01(k + 4);
            const float r = 6.5f + hash01(k) * 30.0f, a = hash01(k + 1) * 6.2831853f, rad = 0.15f + 1.05f * sz * sz;
            const float x = std::cos(a) * r, z = std::sin(a) * r, ph = hash01(k + 3) * 6.2831853f;
            const float y0 = valleyHeight(x, z) + rad + 0.25f + 11.0f * hgt * hgt;
            Sphere sb{Vec3(x, y0 + 0.35f * std::sin(0.6f * t + ph), z), rad, Vec3(1, 1, 1), 0};
            Sphere sp{Vec3(x, y0 + 0.35f * std::sin(0.6f * pt + ph), z), rad, Vec3(1, 1, 1), 0};
            sphereTransform(sb, m);
            sphereTransform(sp, pm);
            out.add(m, pm, kKindSphere, Vec3(1, 1, 1), 0, k, rad, kMatCrystal, nullptr, MeshPart::Glass);
        }
    }

    // "Cristal líquido": gotas macizas de vidrio de colores, en racimos junto a la plataforma y
    // flotando alrededor. Su color es el de la absorción (Beer-Lambert, como el cuarzo): lo que
    // guarda albedo aquí es σ, cuánto absorbe por canal. La magenta absorbe el verde, la cian el
    // rojo, la naranja el azul... así que son intensas en el centro (donde la luz atraviesa más
    // vidrio) y casi transparentes en el borde.
    void addDroplets(const FrameInput& in, InstanceBuilder& out) {
        const float t = in.scene.ocean.time, pt = in.prevScene.ocean.time;
        float m[3][4], pm[3][4];
        const Vec3 absorb[5] = {Vec3(0.15f, 1.9f, 0.35f),  // magenta
                                Vec3(1.9f, 0.25f, 0.12f),  // cian
                                Vec3(0.08f, 0.6f, 2.2f),   // naranja
                                Vec3(2.2f, 1.0f, 0.10f),   // azul
                                Vec3(0.9f, 1.9f, 0.15f)};  // violeta
        for (int g = 0; g < 46; ++g) {
            const uint32_t k = 0xC000u + uint32_t(g) * 8u;
            // Tres racimos junto a la plataforma (en el suelo) y el resto flotando.
            const int cluster = g % 4;
            float x, z, y, rad = 0.18f + 0.55f * hash01(k + 2) * hash01(k + 2);
            if (cluster < 3) {
                const float ca = 0.6f + float(cluster) * 2.1f, cr = 8.5f;
                x = std::cos(ca) * cr + (hash01(k) - 0.5f) * 3.0f;
                z = std::sin(ca) * cr + (hash01(k + 1) - 0.5f) * 3.0f;
                y = valleyHeight(x, z) + rad * (0.8f + 2.5f * hash01(k + 3));
            } else {
                const float r = 7.0f + hash01(k) * 18.0f, a = hash01(k + 1) * 6.2831853f;
                x = std::cos(a) * r;
                z = std::sin(a) * r;
                y = valleyHeight(x, z) + rad + 0.5f + 4.0f * hash01(k + 3);
            }
            const float ph = hash01(k + 4) * 6.2831853f, bob = cluster < 3 ? 0.04f : 0.25f;
            Sphere sg{Vec3(x, y + bob * std::sin(0.8f * t + ph), z), rad, Vec3(1, 1, 1), 0};
            Sphere sp{Vec3(x, y + bob * std::sin(0.8f * pt + ph), z), rad, Vec3(1, 1, 1), 0};
            sphereTransform(sg, m);
            sphereTransform(sp, pm);
            out.add(m, pm, kKindSphere, absorb[hashU(k + 5) % 5u], 0, k, rad, kMatDroplet, nullptr, MeshPart::Glass);
        }
    }

    // Orbes de luz: de noche brillan (y alumbran); de día, esferas de cristal esmerilado.
    void addOrbs(const FrameInput& in, InstanceBuilder& out, std::vector<PointLight>& lights) {
        float m[3][4], pm[3][4];
        lights = valleyLights(in.scene.ocean.time);
        const std::vector<PointLight> prevLights = valleyLights(in.prevScene.ocean.time);
        for (size_t i = 0; i < lights.size(); ++i) {
            Sphere b{lights[i].pos, lights[i].bulbRadius, Vec3(0, 0, 0), 0};
            Sphere pb{prevLights[i].pos, prevLights[i].bulbRadius, Vec3(0, 0, 0), 0};
            sphereTransform(b, m);
            sphereTransform(pb, pm);
            const Vec3& c = lights[i].color;
            const float peak = std::max(c.x, std::max(c.y, c.z));
            if (in.night) out.add(m, pm, kKindBulb, c * (1.1f / peak), 0, 0, lights[i].bulbRadius, kMatPlain, nullptr);
            else out.add(m, pm, kKindSphere, c * (0.8f / peak), 0.1f, 0, lights[i].bulbRadius, kMatPlain, nullptr);
        }
        if (!in.night) lights.clear();
    }

    // El pasto de cerca (grass_field.h). Nada bajo la plataforma: lo que asome por el borde queda
    // dentro de la caja.
    GrassField grass{valleyHeight, [](float x, float z, float side) {
                         return std::fabs(x) < kValleyHalf - 0.5f * side && std::fabs(z) < kValleyHalf - 0.5f * side;
                     }};
};

} // namespace

std::unique_ptr<Scenario> makeValleyScenario() { return std::make_unique<ValleyScenario>(); }
