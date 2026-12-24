// Escenario 0: el mar infinito con esferas y teteras flotando y, en el centro, la plataforma de
// mosaico con zonas techadas, farolas, farolillos y el coche (o la plaza de esferas sin ella).
#include "mesh_library.h"
#include "scenario.h"
#include "textures.h"

#include <algorithm>
#include <cmath>

namespace {

// ---------------------------------------------------------------- la plataforma y sus luces
//
// Una losa de 16x16 de mosaico en el centro del mar, con una farola en cada esquina y tres
// farolillos de colores flotando alrededor.
constexpr float kPlatformHalf = 8.0f;    // 16x16: el coche en el centro y zonas techadas alrededor
constexpr float kPlatformTop = 0.8f;     // por encima de las olas más altas
constexpr float kPlatformBottom = -0.6f; // hundida en el agua

// ---------------------------------------------------------------- zonas techadas
//
// Alrededor del coche, tres zonas con techo para ver cómo se iluminan los rincones a la sombra:
//   - Pérgola noroeste: techo de madera sobre 4 columnas, con una lámpara colgante dentro.
//   - Pérgola noreste: igual, SIN luz: bajo el techo sólo llega la luz ambiente.
//   - Caseta sur: paredes por tres lados y techo, abierta hacia el centro, con lámpara dentro.
// Son cajas (el BLAS de caja en triángulos), de material liso.
struct PlatformBox {
    Vec3 center, half, albedo;
    float refl;
};
std::vector<PlatformBox> platformStructures() {
    const float top = kPlatformTop;
    const Vec3 wood(0.26f, 0.15f, 0.08f), column(0.72f, 0.70f, 0.66f), plaster(0.76f, 0.72f, 0.64f),
        concrete(0.50f, 0.50f, 0.48f);
    std::vector<PlatformBox> B;
    // Pérgolas: x de 2.0 a 7.6 (y su espejo), z de -7.6 a -3.6; techo a 2.7 sobre el suelo.
    for (float sx : {-1.0f, 1.0f}) {
        const float cx = sx * 4.8f, cz = -5.6f;
        B.push_back({Vec3(cx, top + 2.7f, cz), Vec3(2.9f, 0.09f, 2.1f), wood, 0.0f}); // madera mate
        for (float ox : {-2.6f, 2.6f})
            for (float oz : {-1.8f, 1.8f})
                B.push_back({Vec3(cx + ox, top + 1.31f, cz + oz), Vec3(0.09f, 1.31f, 0.09f), column, 0.05f});
    }
    // Caseta: x de -3.2 a 3.2, z de 4.2 a 7.6, abierta hacia -z (el centro).
    B.push_back({Vec3(0.0f, top + 1.4f, 7.5f), Vec3(3.2f, 1.4f, 0.1f), plaster, 0.03f});  // fondo
    B.push_back({Vec3(-3.1f, top + 1.4f, 5.9f), Vec3(0.1f, 1.4f, 1.7f), plaster, 0.03f}); // lados
    B.push_back({Vec3(3.1f, top + 1.4f, 5.9f), Vec3(0.1f, 1.4f, 1.7f), plaster, 0.03f});
    B.push_back({Vec3(0.0f, top + 2.9f, 5.9f), Vec3(3.4f, 0.1f, 1.9f), concrete, 0.03f}); // techo
    return B;
}

// Las luces en el instante t: las 4 farolas (de dos brazos) son fijas (en los huecos que dejan las zonas
// techadas); los farolillos de colores giran despacio alrededor de la plataforma y suben y
// bajan con las olas; las lámparas de la pérgola y la caseta cuelgan de sus techos.
//
// Con lanterns > 0, además, ese número de farolillos pequeños de papel flotando en el mar
// alrededor de la plataforma (un anillo de 12 a 30 de radio), cada uno con su color cálido:
// la escena con muchas luces, donde ReSTIR sí compensa.
constexpr int kPostLights = 8;    // las primeras luces: dos por farola
constexpr float kLedOut = 0.40f;  // a qué distancia del poste está el centro de cada tira
constexpr float kArmTilt = 0.14f; // cuánto suben los brazos hacia fuera

std::vector<PointLight> platformLights(float t, const Ocean& oc, int lanterns) {
    std::vector<PointLight> L;
    const float lampY = kPlatformTop + 2.2f + 0.12f;
    const Vec3 posts[4] = {Vec3(-7.3f, 0, 0.5f), Vec3(7.3f, 0, 0.5f), Vec3(-7.2f, 0, 7.2f), Vec3(7.2f, 0, 7.2f)};
    // Cada farola, dos luces: las tiras de LED de sus dos brazos.
    for (const Vec3& p : posts)
        for (float side : {1.0f, -1.0f})
            L.push_back({Vec3(p.x + side * kLedOut, lampY + 0.13f, p.z), 0.05f, Vec3(1.0f, 0.78f, 0.52f) * 4.8f, 18.0f});
    const Vec3 colors[3] = {Vec3(0.3f, 0.8f, 1.0f), Vec3(1.0f, 0.3f, 0.75f), Vec3(0.5f, 1.0f, 0.4f)};
    for (int i = 0; i < 3; ++i) {
        float a = float(i) * 2.0944f + 0.15f * t;
        float x = std::cos(a) * 10.5f, z = std::sin(a) * 10.5f;
        float y = ocean::height(x, z, oc) + 0.9f + 0.15f * std::sin(1.7f * t + float(i));
        L.push_back({Vec3(x, y, z), 0.22f, colors[i] * 3.5f, 14.0f});
    }
    // Lámparas de interior (pérgola noroeste y caseta), colgadas a 0.35 bajo el techo.
    const Vec3 lamp(1.0f, 0.75f, 0.45f);
    L.push_back({Vec3(-4.8f, kPlatformTop + 2.7f - 0.09f - 0.35f, -5.6f), 0.09f, lamp * 3.0f, 8.0f, true});
    L.push_back({Vec3(0.0f, kPlatformTop + 2.9f - 0.1f - 0.35f, 5.9f), 0.09f, lamp * 3.0f, 8.0f, true});
    const Vec3 warm[5] = {Vec3(1.0f, 0.55f, 0.2f), Vec3(1.0f, 0.35f, 0.12f), Vec3(1.0f, 0.8f, 0.35f),
                          Vec3(1.0f, 0.45f, 0.45f), Vec3(0.95f, 0.65f, 0.3f)};
    for (int i = 0; i < lanterns && int(L.size()) < kMaxLights; ++i) {
        const uint32_t k = uint32_t(i) * 4u;
        // Repartidos uniformemente por el anillo (radio con raíz para que la densidad sea igual).
        float r = std::sqrt(144.0f + hash01(k) * (30.0f * 30.0f - 144.0f)), a = hash01(k + 1) * 6.2831853f;
        float x = std::cos(a) * r, z = std::sin(a) * r;
        float y = ocean::height(x, z, oc) + 0.3f + 0.06f * std::sin(1.3f * t + 6.2831853f * hash01(k + 2));
        L.push_back({Vec3(x, y, z), 0.11f, warm[hashU(k + 3) % 5u] * 1.6f, 6.0f});
    }
    return L;
}

class SeaScenario : public Scenario {
public:
    void build(const FrameInput& in, const SceneAssets& assets, InstanceBuilder& out,
               std::vector<PointLight>& lights) override {
        if (in.platform) addPlatform(in, assets, out, lights);
        else addPlaza(in, assets, out);
        addInfiniteWorld(in, assets, out);
    }

private:
    void addPlatform(const FrameInput& in, const SceneAssets& assets, InstanceBuilder& out,
                     std::vector<PointLight>& lights) {
        float m[3][4], pm[3][4];
        // Plataforma de mosaico (estática).
        const Vec3 half(kPlatformHalf, 0.5f * (kPlatformTop - kPlatformBottom), kPlatformHalf);
        const Vec3 center(0, 0.5f * (kPlatformTop + kPlatformBottom), 0);
        boxTransform(center, half, m);
        out.add(m, m, kKindBox, Vec3(0.5f, 0.5f, 0.5f), 0.2f, 0, 1e6f, kMatMosaic, nullptr);
        // Pérgolas y caseta.
        for (const PlatformBox& b : platformStructures()) {
            boxTransform(b.center, b.half, m);
            out.add(m, m, kKindBox, b.albedo, b.refl, 0, 1e6f, kMatPlain, nullptr);
        }
        // Farolas y farolillos (sólo bombilla).
        lights = platformLights(in.scene.ocean.time, in.scene.ocean, in.lanterns);
        const std::vector<PointLight> prevLights = platformLights(in.prevScene.ocean.time, in.prevScene.ocean, in.lanterns);
        for (size_t i = 0; i < lights.size(); ++i) {
            const PointLight &L = lights[i], &P = prevLights[i];
            if (i < size_t(kPostLights)) {
                // Farola moderna: poste negro fino y dos brazos que suben un poco, cada uno con una tira
                // de LED por debajo (un elipsoide muy plano).
                const bool right = i % 2 == 0;
                const float postX = L.pos.x - (right ? kLedOut : -kLedOut), armY = L.pos.y + 0.03f;
                const Vec3 black(0.018f, 0.018f, 0.020f);
                if (right) {
                    const float h = 0.5f * (armY - 0.02f - kPlatformTop);
                    boxTransform(Vec3(postX, kPlatformTop + h, L.pos.z), Vec3(0.032f, h, 0.032f), m);
                    out.add(m, m, kKindBox, black, 0.06f, 0, 1e6f, kMatPlain, nullptr);
                }
                const float yaw = right ? 1.5707963f : -1.5707963f;
                rotatedBox(Vec3(postX + (right ? 0.31f : -0.31f), armY, L.pos.z), Vec3(0.045f, 0.011f, 0.31f), yaw, -kArmTilt, m);
                out.add(m, m, kKindBox, black, 0.06f, 0, 1e6f, kMatPlain, nullptr);
                rotatedBox(Vec3(L.pos.x, armY + 0.013f - 0.016f, L.pos.z), Vec3(0.034f, 0.009f, 0.17f), yaw, -kArmTilt, m);
                const Vec3 c = L.color * (1.0f / std::max(L.color.x, std::max(L.color.y, L.color.z)));
                if (in.night) out.add(m, m, kKindBulb, c * 1.1f, 0, 0, 0.1f, kMatPlain, nullptr);
                else out.add(m, m, kKindSphere, Vec3(0.75f, 0.74f, 0.70f), 0.04f, 0, 0.1f, kMatPlain, nullptr);
                continue;
            }
            Sphere b{L.pos, L.bulbRadius, Vec3(0, 0, 0), 0}, pb{P.pos, P.bulbRadius, Vec3(0, 0, 0), 0};
            sphereTransform(b, m);
            sphereTransform(pb, pm);
            // De noche la bombilla se ve con el color de su luz. Si su brillo fuera el de lo que
            // emite, el tonemap la dejaría blanca; con un pico de ~1.1 (x1.6 de exposición de
            // noche) la curva fílmica aún conserva el color. De día están apagadas: una esfera
            // mate de cristal esmerilado, que recibe luz como las demás.
            const float peak = std::max(L.color.x, std::max(L.color.y, L.color.z));
            if (in.night || L.indoor) out.add(m, pm, kKindBulb, L.color * (1.1f / peak), 0, 0, L.bulbRadius, kMatPlain, nullptr);
            else out.add(m, pm, kKindSphere, L.color * (0.75f / peak), 0.06f, 0, L.bulbRadius, kMatPlain, nullptr); // papel de su color
        }
        // De día, farolas y farolillos apagados; las lámparas de interior siguen encendidas.
        if (!in.night)
            lights.erase(std::remove_if(lights.begin(), lights.end(), [](const PointLight& l) { return !l.indoor; }),
                         lights.end());
        addCenterModel(in, assets, out, kPlatformTop);
    }

    // Mundo infinito: todos los objetos de la rejilla a menos de la distancia de visión.
    void addInfiniteWorld(const FrameInput& in, const SceneAssets& assets, InstanceBuilder& out) {
        float m[3][4], pm[3][4];
        collectGridObjects(in.camera.pos, in.viewDist, in.scene.ocean, gridNow);
        for (const GridObject& g : gridNow) {
            GridObject prev;
            if (!gridObjectAt(g.ix, g.iz, in.prevScene.ocean, prev) || prev.teapot != g.teapot) prev = g;
            if (g.teapot) {
                if (!assets.teapot) continue;
                meshTransform(g.inst, m);
                meshTransform(prev.inst, pm);
            } else {
                Sphere a{g.center, g.radius, g.albedo, g.reflectivity}, b{prev.center, prev.radius, g.albedo, 0};
                sphereTransform(a, m);
                sphereTransform(b, pm);
            }
            out.add(m, pm, g.teapot ? kKindMesh : kKindSphere, g.albedo, g.reflectivity, g.texSeed, g.radius,
                    kMatProcedural, g.teapot ? assets.teapot : nullptr);
        }
    }

    std::vector<GridObject> gridNow; // se reutiliza de fotograma en fotograma (sin reservar memoria)
};

} // namespace

std::unique_ptr<Scenario> makeSeaScenario() { return std::make_unique<SeaScenario>(); }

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

void addCenterModel(const FrameInput& in, const SceneAssets& assets, InstanceBuilder& out, float top) {
    float m[3][4], pm[3][4];
    if (assets.center) {
        const MeshGPU& cm = *assets.center;
        const MeshInstance mi = centerPose(cm.bmin, cm.bmax, in.scene.ocean.time, top);
        meshTransform(mi, m);
        meshTransform(centerPose(cm.bmin, cm.bmax, in.prevScene.ocean.time, top), pm);
        out.add(m, pm, kKindMesh, Vec3(1, 1, 1), 0.25f, 0, mi.boundRadius, kMatMesh, &cm);
        out.add(m, pm, kKindMesh, Vec3(1, 1, 1), 0.25f, 0, mi.boundRadius, kMatMesh, &cm, MeshPart::Glass); // sus cristales
    } else if (in.scene.meshInst.mesh && assets.teapot) {
        MeshInstance mi = in.scene.meshInst, pmi = in.prevScene.meshInst.mesh ? in.prevScene.meshInst : mi;
        mi.pos = Vec3(0, top, 0);
        pmi.pos = mi.pos;
        meshTransform(mi, m);
        meshTransform(pmi, pm);
        out.add(m, pm, kKindMesh, mi.albedo, mi.reflectivity, 0, mi.boundRadius, kMatPlain, assets.teapot); // porcelana lisa
    }
}

void addPlaza(const FrameInput& in, const SceneAssets& assets, InstanceBuilder& out) {
    float m[3][4], pm[3][4];
    // Esferas animadas...
    const auto& sph = in.scene.spheres;
    for (size_t i = 0; i < sph.size(); ++i) {
        sphereTransform(sph[i], m);
        sphereTransform(i < in.prevScene.spheres.size() ? in.prevScene.spheres[i] : sph[i], pm);
        // Misma semilla de textura que plazaTexSeed() en la CPU.
        out.add(m, pm, kKindSphere, sph[i].albedo, sph[i].reflectivity, tex::mix(uint32_t(i) * 0x9e3779b9u + 0x1234567u),
                sph[i].radius, kMatProcedural, nullptr);
    }
    // ... y la tetera del centro.
    if (in.scene.meshInst.mesh && assets.teapot) {
        const MeshInstance& mi = in.scene.meshInst;
        meshTransform(mi, m);
        meshTransform(in.prevScene.meshInst.mesh ? in.prevScene.meshInst : mi, pm);
        out.add(m, pm, kKindMesh, mi.albedo, mi.reflectivity, 0, mi.boundRadius, kMatPlain, assets.teapot); // porcelana lisa
    }
}
