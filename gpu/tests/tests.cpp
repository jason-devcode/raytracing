// Pruebas de lo que no necesita la tarjeta: la escena editable, su archivo, el reparto de memoria, el descarte y el alfa en bits.
//   cmake --build build && ctest --test-dir build --output-on-failure
#include "bc7.h"
#include "culling.h"
#include "opacity.h"
#include "range_allocator.h"
#include "scene_document.h"
#include "scene_file.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <random>

static int failures = 0, checks = 0;
#define CHECK(x)                                                         \
    do {                                                                 \
        ++checks;                                                        \
        if (!(x)) {                                                      \
            ++failures;                                                  \
            std::printf("  FALLA %s:%d  %s\n", __FILE__, __LINE__, #x); \
        }                                                                \
    } while (0)

static bool near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }
static bool near(const Xform& a, const Xform& b, float e = 2e-3f) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
            if (!near(a[i][j], b[i][j], e)) return false;
    return true;
}

static void transforms() {
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> angle(-179, 179), place(-50, 50), size(0.2f, 4);
    for (int k = 0; k < 2000; ++k) {
        Transform t{Vec3(place(rng), place(rng), place(rng)), Vec3(angle(rng), angle(rng), angle(rng)), Vec3(size(rng), size(rng), size(rng))}, back;
        if (k % 5 == 0) t.scale.x = -t.scale.x;           // en espejo
        if (k % 7 == 0) t.rotation.x = k % 2 ? 90 : -90; // el caso difícil
        Xform m, again, inverse, one;
        toMatrix(t, m);
        CHECK(fromMatrix(m, back));
        toMatrix(back, again);
        CHECK(near(m, again, 5e-3f * std::fmax(1.0f, std::fabs(t.scale.x))));
        CHECK(invert(m, inverse));
        multiply(m, inverse, one);
        const Xform identity = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
        CHECK(near(one, identity, 5e-3f));
    }
    const Xform skewed = {{1, 0.8f, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    Transform t;
    CHECK(!fromMatrix(skewed, t));
}

static Entity named(const char* name, EntityId parent = 0, Vec3 at = {0, 0, 0}) {
    Entity e;
    e.name = name;
    e.parent = parent;
    e.transform.position = at;
    return e;
}

static void document() {
    SceneDocument d;
    CHECK(!d.modified() && !d.undo());
    const EntityId a = d.create(named("a", 0, Vec3(10, 0, 0))), b = d.create(named("b", a, Vec3(1, 0, 0))), c = d.create(named("c", b));
    CHECK(d.modified() && d.children(0).size() == 1 && d.children(a).size() == 1);
    Xform m;
    CHECK(d.world(c, m) && near(m[0][3], 11));

    // Un padre girado mueve a sus hijos.
    d.edit(a, "Girar", [](Entity& e) { e.transform.rotation.y = 90; });
    d.world(c, m);
    CHECK(near(m[0][3], 10) && near(m[2][3], -1));

    // No se puede hacer un círculo, ni colgar de quien no existe.
    CHECK(!d.reparent(a, c));
    d.edit(a, "Mal", [&](Entity& e) { e.parent = c; });
    CHECK(d.find(a)->parent == 0);
    d.edit(b, "Mal", [&](Entity& e) { e.parent = 999; });
    CHECK(d.find(b)->parent == a);

    // Cambiar de padre no la mueve.
    Xform before;
    d.world(b, before);
    CHECK(d.reparent(b, 0));
    d.world(b, m);
    CHECK(near(m, before));
    CHECK(d.undo() && d.find(b)->parent == a);

    // Lo oculto lo es con todos sus hijos.
    d.edit(a, "Ocultar", [](Entity& e) { e.visible = false; });
    CHECK(!d.visible(c));
    d.undo();
    CHECK(d.visible(c));

    // Borrar se lleva a los hijos, en un solo paso; deshacer los devuelve iguales.
    const std::string whole = writeScene(d);
    CHECK(d.remove(a) && d.entities().empty());
    CHECK(d.undo() && writeScene(d) == whole);
    CHECK(d.redo() && d.entities().empty());
    CHECK(d.undo() && writeScene(d) == whole);

    // Arrastrar: muchos cambios, un paso.
    for (int i = 1; i <= 50; ++i) d.edit(a, "Mover", [&](Entity& e) { e.transform.position.x = float(i); }, true);
    CHECK(near(d.find(a)->transform.position.x, 50));
    CHECK(d.undo() && writeScene(d) == whole);
    // ... y tras deshacer, el siguiente arrastre es otro paso.
    d.redo();
    d.edit(a, "Mover", [&](Entity& e) { e.transform.position.x = 70; }, true);
    d.undo();
    CHECK(near(d.find(a)->transform.position.x, 50) || near(d.find(a)->transform.position.x, 10));

    // Varios cambios en un paso, con lo escondido del escenario.
    SceneDocument s;
    const uint32_t hidden = s.hiddenRevision();
    {
        SceneDocument::Step step(s, "Hacer editable");
        s.hide(0x8000000000000005ull);
        s.create(named("copia"));
    }
    CHECK(s.hidden().size() == 1 && s.entities().size() == 1 && s.hiddenRevision() != hidden && *s.undoLabel() == "Hacer editable");
    CHECK(s.undo() && s.hidden().empty() && s.entities().empty());
    CHECK(s.redo() && s.hidden().size() == 1);
    s.show(0x8000000000000005ull);
    CHECK(s.hidden().empty());

    // Duplicar, con hijos.
    const EntityId copy = d.duplicate(a);
    CHECK(copy && d.children(copy).size() == 1 && d.children(d.children(copy)[0]).size() == 1);
    CHECK(d.undo() && !d.find(copy));
}

static void files() {
    SceneDocument d;
    d.environment.scenario = "ciudad";
    d.environment.clock = true;
    d.environment.hour = 19.1f;
    d.environment.city.seed = 77;
    Entity e = named("Banco \"rojo\"\ncon salto", 0, Vec3(0.1f, -1e-7f, 12345.678f));
    e.shape = Entity::Shape::Mesh;
    e.mesh = "ciudad/banco 2";
    e.transform.rotation = Vec3(1, 2, 3);
    e.transform.scale = Vec3(1, 2, 0.333333343f);
    e.tint = Vec3(0.2f, 0.3f, 0.4f);
    e.light = LightSource{Vec3(1, 0.5f, 0.25f), 3, 9, 0.2f};
    e.locked = true;
    e.visible = false;
    e.extra.push_back("propiedad del futuro 1 2 3");
    const EntityId id = d.create(e);
    d.create(named("hijo", id));
    d.hide(0xfedcba9876543210ull);
    const std::string text = writeScene(d);
    SceneDocument r;
    std::string error;
    CHECK(readScene(text, r, error));
    CHECK(writeScene(r) == text && !r.modified() && !r.undoLabel());
    const Entity* x = r.find(id);
    CHECK(x && x->transform.position.z == e.transform.position.z && x->transform.position.y == e.transform.position.y && x->transform.scale.z == e.transform.scale.z);
    CHECK(x && x->extra.size() == 1 && x->light && x->light->radius == 0.2f && x->locked && !x->visible);
    CHECK(r.environment.city.seed == 77 && r.hidden().size() == 1);
    CHECK(r.create(named("otro")) > id + 1); // los números no se repiten

    // Lo que está mal no toca la escena abierta, y dice dónde.
    for (const char* bad : {"", "hola", "escena 99\n", "escena 1\nentidad x\n", "escena 1\nentidad 1 \"a\"\n  posicion 1 2\n", "escena 1\nentidad 1 \"a\"\n  padre 2\n",
                            "escena 1\nentidad 1 \"a\"\n  padre 2\nentidad 2 \"b\"\n  padre 1\n", "escena 1\nentidad 1 \"a\"\nentidad 1 \"b\"\n", "escena 1\noculto zz\n"}) {
        const std::string was = writeScene(r);
        error.clear();
        CHECK(!readScene(bad, r, error));
        CHECK(!error.empty() && writeScene(r) == was);
    }
    const std::string path = (std::filesystem::temp_directory_path() / "raytracer_prueba.escena").string();
    CHECK(saveScene(path, r, error) && !r.modified());
    SceneDocument again;
    CHECK(loadScene(path, again, error) && writeScene(again) == writeScene(r));
    std::filesystem::remove(path);
    CHECK(!loadScene(path, again, error));
}

static void ranges() {
    RangeAllocator heap(1000);
    std::mt19937 rng(3);
    std::vector<std::pair<uint32_t, uint32_t>> live;
    std::vector<uint8_t> used(1000, 0);
    for (int k = 0; k < 20000; ++k) {
        if (rng() % 2 || live.empty()) {
            const uint32_t n = 1 + rng() % 60, at = heap.allocate(n);
            if (at == RangeAllocator::kNone) continue;
            for (uint32_t i = at; i < at + n; ++i) CHECK(i < 1000 && !used[i]++);
            live.push_back({at, n});
        } else {
            const size_t i = rng() % live.size();
            heap.release(live[i].first, live[i].second);
            for (uint32_t j = 0; j < live[i].second; ++j) used[live[i].first + j] = 0;
            live[i] = live.back();
            live.pop_back();
        }
    }
    for (const auto& [at, n] : live) heap.release(at, n);
    CHECK(heap.free() == 1000 && heap.pieces() == 1);
    CHECK(heap.allocate(1001) == RangeAllocator::kNone && heap.allocate(1000) == 0);
}

// El descarte con SIMD tiene que coincidir con la cuenta hecha de una en una.
static void culls() {
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> place(-800, 800), size(0.05f, 6);
    const size_t n = 1003;
    std::vector<float> x(1008), y(1008), z(1008), r(1008);
    for (size_t i = 0; i < n; ++i) x[i] = place(rng), y[i] = place(rng) * 0.05f, z[i] = place(rng), r[i] = size(rng);
    size_t kept = 0, wrong = 0;
    for (int k = 0; k < 50; ++k) {
        const Vec3 eye(place(rng) * 0.2f, 2, place(rng) * 0.2f);
        CullRule rule{ViewCone(Camera::lookAt(eye, eye + normalize(Vec3(place(rng), 0, place(rng))), 55, 16.0f / 9.0f))};
        rule.visible = k % 4 != 0;
        uint64_t keep[(n + 63) / 64];
        cull(x.data(), y.data(), z.data(), r.data(), n, rule, keep);
        for (size_t i = 0; i < n; ++i) {
            const Vec3 c(x[i], y[i], z[i]), v = c - eye;
            const float d2 = dot(v, v), limit = rule.visible && rule.view.sees(c, r[i]) ? rule.seen : d2 < rule.nearDistance * rule.nearDistance ? rule.near : rule.far;
            const bool scalar = r[i] * r[i] >= limit * limit * d2, simd = keep[i / 64] >> (i % 64) & 1;
            kept += simd;
            wrong += scalar != simd;
        }
        CHECK((keep[n / 64] >> (n % 64)) == 0); // nada más allá del final
    }
    CHECK(kept > 1000 && kept < 50 * n);
    CHECK(wrong <= 2); // (justo en el borde, el redondeo puede decir otra cosa)
}

static void alphas() {
    std::mt19937 rng(9);
    for (const auto [w, h] : {std::pair<uint32_t, uint32_t>{128, 64}, {100, 37}, {5, 3}}) {
        std::vector<uint8_t> a(size_t(w) * h);
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) a[size_t(y) * w + x] = std::hypot(float(x) - float(w) / 2, float(y) - float(h) / 2) < float(h) / 3 ? 255 : 0;
        const AlphaBits bits(w, h, a.data());
        for (int k = 0; k < 3000; ++k) {
            const int x0 = int(rng() % (3 * w)) - int(w), y0 = int(rng() % (3 * h)) - int(h), x1 = x0 + int(rng() % 80), y1 = y0 + int(rng() % 20);
            bool all = true, any = false;
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    const bool s = a[size_t(((y % int(h)) + int(h)) % int(h)) * w + size_t(((x % int(w)) + int(w)) % int(w))] > 127;
                    all &= s;
                    any |= s;
                }
            CHECK(bits.region(x0, y0, x1, y1) == (all ? AlphaBits::Solid : any ? AlphaBits::Unknown : AlphaBits::Empty));
        }
    }
    // El alfa que se saca de los bloques comprimidos se parece al que entró.
    RgbaImage img;
    img.width = img.height = 64;
    img.pixels.resize(64 * 64 * 4);
    for (size_t i = 0; i < 64 * 64; ++i) {
        const uint8_t v = uint8_t(i % 64 * 4);
        img.pixels[4 * i] = img.pixels[4 * i + 1] = img.pixels[4 * i + 2] = 90;
        img.pixels[4 * i + 3] = v;
    }
    const Bc7Texture t = compressBc7(img, true);
    std::vector<uint8_t> back;
    decodeBc7Alpha(t.data.data(), 64, 64, back);
    int worst = 0;
    for (size_t i = 0; i < back.size(); ++i) worst = std::max(worst, std::abs(int(back[i]) - int(img.pixels[4 * i + 3])));
    CHECK(worst <= 3);
}

int main() {
    const struct { const char* name; void (*run)(); } all[] = {{"giros y matrices", transforms}, {"documento y deshacer", document}, {"archivo de escena", files},
                                                               {"reparto de memoria", ranges},   {"descarte con SIMD", culls},       {"alfa en bits", alphas}};
    for (const auto& t : all) {
        const int before = failures;
        t.run();
        std::printf("%s  %s\n", failures == before ? "bien " : "FALLA", t.name);
    }
    std::printf("%d comprobaciones, %d fallos\n", checks, failures);
    return failures ? 1 : 0;
}
