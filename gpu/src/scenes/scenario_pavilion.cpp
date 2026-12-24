// Un pabellón de cristal en un parque, al atardecer (o de noche, con N).
//
// El edificio es un modelo descargado (assets/pabellon/pabellon.glb): una sola malla con sus
// texturas, sin cristales ni luces. Todo lo demás se pone aquí: los vidrios de los ventanales, las
// lámparas de dentro, las balizas del camino, el fuego de la terraza y el bosque. El terreno (prado,
// camino y carretera) lo traza el shader (parkHeight en shaders/rt/valley.glsl).
#include "grass_field.h"
#include "mesh_library.h"
#include "scene_loader.h"
#include "foliage.h"
#include "scenario.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace {

constexpr float kModelScale = 0.5f, kModelDrop = 0.2f; // el modelo mide 92 m y pisa algo por encima de 0
constexpr float kPathX = -9.6f, kPathHalf = 3.3f;      // el camino a la puerta
constexpr float kRoadHalf = 3.2f;
const Vec3 kWarm(1.0f, 0.53f, 0.20f);

float smooth(float a, float b, float v) {
    const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Las mismas fórmulas que roadCenter() y parkHeight() del shader.
float roadCenter(float x) { return 33.0f + 0.004f * x * x; }
float parkHeight(float x, float z) {
    const float road = std::fabs(z - roadCenter(x));
    const float left = (1.0f - smooth(-20.5f, -15.0f, x)) * 0.6f;
    const float right = smooth(-5.5f, -3.0f, x) * (0.5f + (0.85f * smooth(-15.0f, 8.0f, z) - 0.35f) * smooth(12.0f, 18.0f, x));
    const float beds = (left + right) * (1.0f - smooth(25.0f, 29.5f, z));
    const float dz = z - std::clamp(z, 0.0f, 30.0f), r = std::sqrt(x * x + dz * dz);
    const float hills = 4.0f + 2.5f * std::sin(x * 0.035f + 0.7f) * std::sin(z * 0.029f + 1.9f);
    return beds + smooth(42.0f, 90.0f, r) * smooth(5.0f, 32.0f, road) * hills;
}

// Dónde está el fuego: el cuenco de la terraza.
const Vec3 kFire(4.05f, 2.45f, 22.25f);

// Los vidrios: un cuadrado por hueco de la carpintería. Cada uno va girado una pizca, como en una
// fachada de verdad, y por eso el reflejo del cielo se quiebra de un vidrio a otro.
Mesh makePavilionWindows() {
    std::vector<Vec3> P;
    std::vector<uint32_t> I;
    uint32_t k = 0x7700u;
    auto wall = [&](float x0, float z0, float x1, float z1, float y0, float y1, int cols, int rows) {
        const Vec3 along(x1 - x0, 0, z1 - z0), n = normalize(cross(along, Vec3(0, 1, 0)));
        for (int r = 0; r < rows; ++r)
            for (int c = 0; c < cols; ++c, k += 4) {
                const float a = (hash01(k) - 0.5f) * 0.006f, b = (hash01(k + 1) - 0.5f) * 0.006f;
                const uint32_t i = uint32_t(P.size());
                for (int q = 0; q < 4; ++q) {
                    const float u = (float(c) + float(q & 1)) / float(cols), v = (float(r) + float(q >> 1)) / float(rows);
                    P.push_back(Vec3(x0, y0 + (y1 - y0) * v, z0) + along * u + n * ((q & 1 ? a : -a) + (q >> 1 ? b : -b)));
                }
                I.insert(I.end(), {i, i + 1, i + 3, i, i + 3, i + 2});
            }
    };
    const float d = kModelDrop;
    wall(-3.6f, 14.62f, 12.1f, 14.62f, 1.6f - d, 7.4f - d, 12, 4); // el comedor, hacia la terraza
    wall(12.0f, 14.62f, 12.0f, 3.3f, 1.6f - d, 7.4f - d, 9, 4);    // y hacia el porche
    wall(-12.05f, 9.35f, -5.5f, 9.35f, 0.9f - d, 7.5f - d, 5, 4);  // el vestíbulo: la entrada
    wall(-12.05f, 2.1f, -12.05f, 9.35f, 0.9f - d, 7.5f - d, 5, 4); // y hacia el jardín
    // La barandilla de la terraza.
    wall(-4.2f, 24.05f, 5.2f, 24.05f, 1.35f, 2.40f, 7, 1);
    wall(-4.2f, 16.0f, -4.2f, 24.05f, 1.35f, 2.40f, 6, 1);
    wall(5.2f, 24.05f, 5.2f, 21.2f, 1.35f, 2.40f, 2, 1);
    Mesh m;
    m.setTriangles(std::move(P), std::move(I), {});
    return m;
}

class PavilionScenario final : public Scenario {
public:
    explicit PavilionScenario(const std::string& file) : file(file) {}
    const ScenarioInfo& info() const override {
        static const ScenarioInfo i = [] {
            ScenarioInfo i{"pabellon", "El pabellón"};
            i.shader = 3;
            i.sunset = true;
            i.fog = 420;
            return i;
        }();
        return i;
    }
    bool available() const override { return std::filesystem::exists(file); }
    bool heavy() const override { return true; }
    bool load(SceneLoader& loader, std::string& error) override {
        return loader.model(file, info().title, {}, [&](const Mesh& mesh, const std::vector<Mesh>&) {
            MeshLibrary& lib = loader.meshes;
            std::string err;
            const bool ok = lib.add(mesh, error, "pabellon") >= 0;
            lib.add(makePavilionWindows(), err, "vidrios");
            for (uint32_t i = 0; i < 3; ++i) {
                lib.add(makeTree(i + 1), err, "arbol " + std::to_string(i));
                lib.add(makeBush(i + 1, i > 0), err, "arbusto " + std::to_string(i)); // el primero verde; los otros, con flores
            }
            lib.add(makeTuft(1), err, "mata");
            lib.add(makeRock(1), err, "roca");
            return ok;
        }, error);
    }
    void unload() override { fixed.reset(); }
    void start(FlyCamera& camera, Look&, bool& night) const override {
        // Desde la carretera, con el camino y la entrada a la izquierda y la terraza a la derecha.
        camera.pos = Vec3(-11.2f, 4.3f, 37.0f);
        camera.yaw = -1.10f;
        camera.pitch = -0.05f;
        camera.minY = 0.4f;
        night = false; // se llega al atardecer; N, de noche
    }
    void build(BuildContext& ctx) override {
        const MeshGPU* mesh = ctx.meshes.find("pabellon");
        if (!mesh) return;
        if (!fixed) {
            fixed = std::make_unique<InstanceBatch>(ctx.store);
            const Xform m = {{kModelScale, 0, 0, 0}, {0, kModelScale, 0, -kModelDrop}, {0, 0, kModelScale, 0}};
            fixed->add(m, {kKindMesh, Vec3(1, 1, 1), 0, 0, 0.5f * kModelScale * length(mesh->bmax - mesh->bmin), kMatMesh, mesh});
            if (const MeshGPU* windows = ctx.meshes.find("vidrios")) fixed->add(kIdentity, {kKindMesh, Vec3(0.94f, 0.96f, 0.95f), 0, 0, 20.0f, kMatPane, windows, MeshPart::Solid, true});
            addPlants(ctx.meshes, *fixed);
        }
        ctx.out.add(*fixed);
        addLamps(ctx.out, ctx.lights);
        addFire(ctx.in, ctx.out, ctx.lights);
        addSign(ctx.out, ctx.lights);
        addUmbrella(ctx.out);
        grass.build(ctx.in, ctx.meshes, ctx.out);
    }

private:
    std::string file;
    std::unique_ptr<InstanceBatch> fixed; // el edificio, los vidrios y las plantas
    static void box(InstanceBuilder& out, const Vec3& c, const Vec3& half, const Vec3& color) {
        Xform m;
        boxTransform(c, half, m);
        out.add(m, m, kKindBox, color, 0.02f, 0, 1.0f, kMatPlain, nullptr);
    }
    static void lamp(InstanceBuilder& out, std::vector<PointLight>& lights, const Vec3& p, float radius, float power, float range) {
        Xform m;
        sphereTransform(Sphere{p, radius, Vec3(0, 0, 0), 0}, m);
        out.add(m, m, kKindBulb, kWarm * 0.55f, 0, 0, radius, kMatPlain, nullptr);
        lights.push_back({p, radius, kWarm * power, range});
    }

    void addLamps(InstanceBuilder& out, std::vector<PointLight>& lights) {
        const Vec3 black(0.02f, 0.02f, 0.022f);
        // Colgadas del techo del comedor, sobre las mesas, a dos alturas.
        for (int i = 0; i < 5; ++i)
            for (int j = 0; j < 3; ++j) {
                const float y = ((i + j) & 1) ? 4.3f : 4.8f;
                const Vec3 p(-1.6f + 3.0f * float(i), y, 5.6f + 3.4f * float(j));
                box(out, Vec3(p.x, 0.5f * (y + 6.7f), p.z), Vec3(0.012f, 0.5f * (6.7f - y), 0.012f), black);
                lamp(out, lights, p, 0.13f, 8.0f, 11.0f);
            }
        // El vestíbulo, alto, y la sala del fondo del comedor.
        for (int i = 0; i < 4; ++i) {
            const Vec3 p(-8.8f, (i & 1) ? 5.0f : 5.6f, 7.2f - 4.6f * float(i));
            box(out, Vec3(p.x, 0.5f * (p.y + 7.4f), p.z), Vec3(0.012f, 0.5f * (7.4f - p.y), 0.012f), black);
            lamp(out, lights, p, 0.15f, 8.0f, 11.0f);
        }
        // Focos bajo los dos porches de madera.
        for (int i = 0; i < 2; ++i) lamp(out, lights, Vec3(-10.6f + 2.8f * float(i), 4.25f, 11.8f), 0.06f, 7.0f, 8.0f);
        for (int i = 0; i < 3; ++i) lamp(out, lights, Vec3(14.2f, 4.25f, 4.6f + 4.0f * float(i)), 0.06f, 7.0f, 8.0f);
        // Balizas a los lados del camino: un poste con la luz bajo su tapa.
        for (int i = 0; i < 4; ++i)
            for (int s = -1; s <= 1; s += 2) {
                const float x = kPathX + float(s) * (kPathHalf + 0.35f), z = 17.2f + 3.6f * float(i), y = parkHeight(x, z);
                box(out, Vec3(x, y + 0.33f, z), Vec3(0.075f, 0.36f, 0.075f), black);
                box(out, Vec3(x, y + 0.95f, z), Vec3(0.085f, 0.025f, 0.085f), black);
                for (int c = 0; c < 4; ++c)
                    box(out, Vec3(x + ((c & 1) ? 0.07f : -0.07f), y + 0.81f, z + ((c & 2) ? 0.07f : -0.07f)), Vec3(0.008f, 0.13f, 0.008f), black);
                lamp(out, lights, Vec3(x, y + 0.80f, z), 0.055f, 7.0f, 7.0f);
            }
        // Focos de jardín escondidos entre las plantas: no se ven, sólo su luz en las hojas.
        const float spots[12][2] = {{-14.3f, 27.8f}, {-15.8f, 24.2f}, {-14.4f, 20.0f}, {-4.6f, 29.3f}, {-0.8f, 29.4f}, {3.2f, 29.5f},
                                    {7.4f, 29.6f},   {11.6f, 29.7f},  {15.8f, 29.0f},  {-18.5f, 24.5f}, {17.8f, 24.0f}, {-20.5f, 17.0f}};
        for (const auto& s : spots) lights.push_back({Vec3(s[0], parkHeight(s[0], s[1]) + 0.55f, s[1]), 0.05f, kWarm * 4.0f, 5.0f});
    }

    // La llama es una esfera que el shader recorre como un volumen de fuego (flame() en
    // rt/optics.glsl). Su luz tiembla con dos ondas que no se repiten a la vez.
    void addFire(const FrameInput& in, InstanceBuilder& out, std::vector<PointLight>& lights) {
        Xform m;
        const float r = 0.75f, t = in.scene.ocean.time;
        sphereTransform(Sphere{kFire + Vec3(0, 0.42f, 0), r, Vec3(1, 1, 1), 0}, m);
        out.add(m, m, kKindSphere, Vec3(1, 1, 1), 0, 7, r, kMatFlame, nullptr, MeshPart::Solid, true);
        const float flicker = 1.0f + 0.13f * std::sin(9.1f * t) * std::sin(5.3f * t + 1.0f) + 0.08f * std::sin(17.0f * t);
        lights.push_back({kFire + Vec3(0.04f * std::sin(7.0f * t), 0.65f, 0.04f * std::sin(6.1f * t + 2.0f)), 0.2f,
                          Vec3(1.0f, 0.40f, 0.11f) * (9.0f * flicker), 10.0f});
    }

    // Árboles y arbustos: siempre los mismos, así que se colocan una vez.
    struct Plant {
        Xform m;
        int mesh; // 0..2 árbol, 3 arbusto, 4 y 5 con flores
        float radius;
        uint32_t seed;
    };
    std::vector<Plant> plants;

    void plant(float x, float z, float scale, float stretch, int mesh, uint32_t seed) {
        Plant p;
        rotatedBox(Vec3(x, parkHeight(x, z), z), Vec3(scale, scale * stretch, scale), hash01(seed + 91) * 6.2831853f, 0, p.m);
        p.mesh = mesh;
        p.radius = mesh < 3 ? 6.0f * scale : 1.2f * scale;
        p.seed = seed;
        plants.push_back(p);
    }
    void place() {
        // Los que enmarcan la vista, con sus ramas asomando por arriba.
        plant(-14.6f, 19.6f, 1.15f, 1.05f, 0, 11);
        plant(17.0f, 27.0f, 1.25f, 1.10f, 1, 12);
        plant(-22.5f, 17.0f, 1.25f, 1.0f, 2, 13);
        plant(-19.0f, 9.0f, 0.85f, 0.9f, 1, 14);
        // El bosque: una rejilla desordenada alrededor. Delante, entre la carretera y la cámara, nada.
        uint32_t k = 0x31000u;
        for (int iz = -20; iz <= 15; ++iz)
            for (int ix = -20; ix <= 20; ++ix, k += 8) {
                const float x = 5.4f * (float(ix) + 0.9f * (hash01(k) - 0.5f)), z = 5.4f * (float(iz) + 0.9f * (hash01(k + 1) - 0.5f));
                if (std::fabs(x) < 22.5f && z > -27.0f && z < 28.0f) continue;                 // el pabellón y su jardín
                if (std::fabs(z - roadCenter(x)) < kRoadHalf + 3.0f) continue;                  // la carretera
                if (z > 25.0f && std::fabs(x) < 30.0f + 0.6f * (z - 25.0f)) continue;           // la vista
                const float r = std::sqrt(x * x + z * z);
                if (r > 108.0f || hash01(k + 2) > (r < 75.0f ? 0.97f : 0.6f)) continue;
                // Un claro hacia donde se pone el sol, visto desde la cámara de partida: se ve ponerse entre los árboles.
                const float along = (x + 11.2f) * kSunsetDir.x + (z - 37.0f) * kSunsetDir.z, across = std::fabs((x + 11.2f) * kSunsetDir.z - (z - 37.0f) * kSunsetDir.x);
                const bool gap = along > 0.0f && across < 6.5f;
                if (gap && hash01(k + 3) > 0.25f) continue;
                plant(x, z, (gap ? 0.5f : 1.0f) + 0.5f * hash01(k + 4), 0.95f + 0.3f * hash01(k + 5), int(hashU(k + 6) % 3u), k);
            }
        // Arbustos: el talud de la terraza, los lados del camino y los bordes del jardín.
        auto row = [&](float x0, float z0, float x1, float z1, int n, float size, float wide, int flowers) {
            for (int i = 0; i < n; ++i, k += 8) {
                const float t = (float(i) + 0.8f * hash01(k)) / float(n);
                const float x = x0 + (x1 - x0) * t + wide * (hash01(k + 1) - 0.5f), z = z0 + (z1 - z0) * t + wide * (hash01(k + 2) - 0.5f);
                const bool flower = int(hashU(k + 3) % 10u) < flowers;
                plant(x, z, size * (0.6f + 0.8f * hash01(k + 4)), 0.8f + 0.4f * hash01(k + 5), flower ? 4 + int(hashU(k + 6) & 1u) : 3, k);
            }
        };
        row(-5.2f, 26.0f, 7.0f, 26.6f, 26, 0.72f, 1.3f, 5);
        row(5.5f, 26.3f, 15.5f, 26.6f, 20, 0.75f, 1.4f, 6);
        row(-4.6f, 28.2f, 14.0f, 28.6f, 46, 0.46f, 1.5f, 8);
        row(16.3f, 25.0f, 20.0f, 12.0f, 18, 0.70f, 1.6f, 4);
        row(-5.0f, 19.0f, -4.9f, 28.5f, 15, 0.50f, 0.5f, 6);
        row(-14.4f, 16.0f, -14.2f, 28.5f, 24, 0.60f, 1.2f, 7);
        row(-16.5f, 21.0f, -15.8f, 28.6f, 16, 0.75f, 2.0f, 4);
        row(-21.0f, -20.0f, -23.5f, 19.0f, 26, 0.65f, 2.0f, 3);
        row(17.5f, -20.0f, 20.5f, 10.0f, 22, 0.65f, 2.0f, 3);
        row(-13.0f, -25.0f, 13.0f, -25.0f, 14, 0.75f, 1.5f, 2);
    }
    // Matas de gramíneas altas y rocas entre los arbustos.
    void addTufts(const MeshLibrary& meshes, InstanceBatch& out) {
        Xform m;
        const MeshGPU *tuft = meshes.find("mata"), *rock = meshes.find("roca");
        for (uint32_t i = 0; tuft && i < 46; ++i) {
            const uint32_t k = 0x8800u + i * 8u;
            const bool left = i % 2u == 0;
            const float x = left ? -13.7f - 3.4f * hash01(k) : -4.9f + 20.0f * hash01(k);
            const float z = left ? 18.0f + 11.0f * hash01(k + 1) : 27.0f + 2.4f * hash01(k + 1);
            const float w = 0.75f + 0.45f * hash01(k + 2);
            rotatedBox(Vec3(x, parkHeight(x, z) - 0.03f, z), Vec3(w, w, w), 6.28f * hash01(k + 4), 0, m);
            out.add(m, {kKindMesh, Vec3(1, 1, 1), 0, k, 1.2f * w, kMatLeaf, tuft});
        }
        const float rocks[7][3] = {{-14.6f, 26.6f, 0.75f}, {-15.9f, 25.6f, 0.95f}, {-14.0f, 22.9f, 0.5f}, {-4.9f, 27.2f, 0.5f},
                                   {2.6f, 29.0f, 0.42f},   {10.5f, 29.2f, 0.55f},  {-17.6f, 27.6f, 0.6f}};
        for (uint32_t i = 0; rock && i < 7; ++i) {
            const float x = rocks[i][0], z = rocks[i][1], r = rocks[i][2];
            rotatedBox(Vec3(x, parkHeight(x, z) + 0.15f * r, z), Vec3(r, 0.62f * r, 0.8f * r), 2.1f * float(i), 0, m);
            out.add(m, {kKindMesh, Vec3(0.11f, 0.105f, 0.10f), 0, i, r, kMatPlain, rock});
        }
    }
    // El rótulo de la chimenea, letra a letra y trazo a trazo: cada trazo es una caja.
    void addSign(InstanceBuilder& out, std::vector<PointLight>& lights) {
        struct Stroke {
            float x0, y0, x1, y1;
        };
        auto letter = [&](char c, float x, float y, float h) { // ancho 0.7, alto 1
            static const Stroke T[] = {{0, 1, 0.7f, 1}, {0.35f, 0, 0.35f, 1}}, H[] = {{0, 0, 0, 1}, {0.65f, 0, 0.65f, 1}, {0, 0.5f, 0.65f, 0.5f}},
                                E[] = {{0, 0, 0, 1}, {0, 0, 0.55f, 0}, {0, 0.5f, 0.5f, 0.5f}, {0, 1, 0.55f, 1}},
                                A[] = {{0, 0, 0.35f, 1}, {0.7f, 0, 0.35f, 1}, {0.13f, 0.33f, 0.57f, 0.33f}},
                                U[] = {{0, 0.2f, 0, 1}, {0.62f, 0.2f, 0.62f, 1}, {0, 0.2f, 0.15f, 0}, {0.62f, 0.2f, 0.47f, 0}, {0.15f, 0, 0.47f, 0}},
                                R[] = {{0, 0, 0, 1}, {0, 1, 0.45f, 1}, {0.45f, 1, 0.58f, 0.85f}, {0.58f, 0.85f, 0.58f, 0.65f}, {0.58f, 0.65f, 0.45f, 0.5f}, {0, 0.5f, 0.45f, 0.5f}, {0.3f, 0.5f, 0.62f, 0}};
            const Stroke* from = c == 'T' ? T : c == 'H' ? H : c == 'E' ? E : c == 'A' ? A : c == 'U' ? U : R;
            const int n = c == 'T' ? 2 : c == 'H' || c == 'A' ? 3 : c == 'E' ? 4 : c == 'U' ? 5 : 7;
            for (int i = 0; i < n; ++i) {
                const Stroke& k = from[i];
                const float dx = (k.x1 - k.x0) * h, dy = (k.y1 - k.y0) * h, len = std::sqrt(dx * dx + dy * dy), w = 0.065f * h;
                const float a = 0.5f * len + 0.8f * w, ux = dx / len, uy = dy / len;
                const Xform m = {{ux * a, -uy * w, 0, x + (k.x0 + k.x1) * 0.5f * h}, {uy * a, ux * w, 0, y + (k.y0 + k.y1) * 0.5f * h}, {0, 0, 0.03f, 12.40f}};
                out.add(m, m, kKindBox, Vec3(0.92f, 0.90f, 0.86f), 0, 0, 1.0f, kMatPlain, nullptr);
            }
        };
        const char* top = "THE";
        const char* bottom = "AURA";
        for (int i = 0; i < 3; ++i) letter(top[i], -5.10f + 0.36f * float(i), 4.90f, 0.40f);
        for (int i = 0; i < 4; ++i) letter(bottom[i], -5.42f + 0.52f * float(i), 4.20f, 0.56f);
        lights.push_back({Vec3(-4.4f, 3.9f, 13.6f), 0.05f, kWarm * 3.0f, 4.0f}); // el foco que lo alumbra
    }
    // Una segunda sombrilla, como la que trae el modelo.
    void addUmbrella(InstanceBuilder& out) {
        const Vec3 at(13.2f, 1.45f, 19.3f);
        box(out, at + Vec3(0, 1.3f, 0), Vec3(0.035f, 1.3f, 0.035f), Vec3(0.03f, 0.03f, 0.03f));
        for (int i = 0; i < 8; ++i) { // ocho paños, cajas finas inclinadas hacia fuera
            const float a = 0.7853982f * (float(i) + 0.5f), c = std::cos(a), s = std::sin(a), R = 1.9f, half = 0.5f * R, w = 0.80f, drop = 0.42f;
            // Triángulos no hay: dos cajas por paño, más estrecha la de dentro.
            for (int q = 0; q < 2; ++q) {
                const float r0 = 0.5f * R * float(q), mid = r0 + 0.5f * half, wide = w * (q ? 0.92f : 0.46f);
                const Xform m = {{c * 0.5f * half, 0, -s * wide, at.x + c * mid},
                                 {-0.5f * half * drop / 1.0f, 0.012f, 0, at.y + 2.72f - mid * drop},
                                 {s * 0.5f * half, 0, c * wide, at.z + s * mid}};
                out.add(m, m, kKindBox, Vec3(0.15f, 0.155f, 0.175f), 0, 0, 1.0f, kMatPlain, nullptr);
            }
        }
    }
    void addPlants(const MeshLibrary& meshes, InstanceBatch& out) {
        addTufts(meshes, out);
        if (plants.empty()) place();
        for (const Plant& p : plants)
            if (const MeshGPU* mesh = meshes.find((p.mesh < 3 ? "arbol " : "arbusto ") + std::to_string(p.mesh % 3))) out.add(p.m, {kKindMesh, Vec3(1, 1, 1), 0, p.seed, p.radius, kMatLeaf, mesh});
    }

    // Sin pasto: el jardín del modelo (que trae el suyo), el camino, la carretera y los parterres.
    GrassField grass{parkHeight, [](float x, float z, float side) {
                         const float h = 0.5f * side;
                         if (std::fabs(z - roadCenter(x)) < kRoadHalf + 0.35f + h) return true;
                         if (x > -20.5f - h && x < 17.5f + h && z > -23.0f - h && z < 19.0f + h) return true;
                         if (x > -5.5f - h && x < 17.8f + h && z < roadCenter(x) && z > 0.0f) return true;
                         if (x > -17.0f - h && x < kPathX && z < roadCenter(x) && z > 14.0f) return true;
                         return std::fabs(x - kPathX) < kPathHalf + h && z > 0.0f && z < roadCenter(x);
                     }};
};

} // namespace

std::unique_ptr<Scenario> makePavilionScenario(const std::string& file) { return std::make_unique<PavilionScenario>(file); }
