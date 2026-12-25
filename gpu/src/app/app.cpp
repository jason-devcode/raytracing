#include "app.h"
#include "common_meshes.h"
#include "scene_file.h"
#include "scene_loader.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <thread>
#include <utility>

const char* aaName(AaMode m) {
    switch (m) {
        case AaMode::Dlss: return "DLSS";
        case AaMode::Native: return "nativo";
        case AaMode::NativeTaa: return "nativo + TAA";
        case AaMode::NativeSsaa4: return "nativo + SSAA x4";
    }
    return "?";
}

bool Settings::parse(int argc, char** argv) {
    paths.center = RT_ASSETS_DIR "/carconcept/CarConcept.glb";
    paths.garage = RT_ASSETS_DIR "/garaje/garaje.glb";
    paths.pavilion = RT_ASSETS_DIR "/pabellon/pabellon.glb";
    paths.city = RT_ASSETS_DIR "/ciudad";
    paths.study = RT_ASSETS_DIR "/estudio/estudio.glb";
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--no-vsync") vsync = false;
        else if (arg == "--centro" && i + 1 < argc) paths.center = argv[++i];
        else if (arg == "--restir") restir = true;
        else if (arg == "--sin-restir") restir = false;
        else if (arg == "--sin-gi") gi = false;
        else if (arg == "--escenario" && i + 1 < argc) firstScenario = argv[++i];
        else if (arg == "--escena" && i + 1 < argc) sceneFile = argv[++i];
        else if (arg == "--interior" && i + 1 < argc) {
            paths.garage = argv[++i];
            firstScenario = "garaje";
        } else if (arg == "--estudio" && i + 1 < argc) {
            paths.study = argv[++i];
            firstScenario = "estudio";
        } else if (arg == "--pabellon" && i + 1 < argc) {
            paths.pavilion = argv[++i];
            firstScenario = "pabellon";
        }
        else if (arg == "--material" && i + 1 < argc) { // en el plano: foto | procedural | mezcla | tres
            const std::string m = argv[++i];
            look.plane.mode = m == "foto" ? PlaneLook::Photo : m == "mezcla" || m == "mosaico" ? PlaneLook::Mixed : m == "tres" ? PlaneLook::Split : PlaneLook::Procedural;
            look.plane.tiles = m == "mosaico";
        }
        else if (arg == "--plano" && i + 4 < argc) { // desgaste, grietas, suciedad y relieve
            for (float* v : {&look.plane.wear, &look.plane.cracks, &look.plane.dirt, &look.plane.relief}) *v = float(std::atof(argv[++i]));
        }
        else if (arg == "--vista" && i + 1 < argc) benchView = argv[++i]; // benchmark: sólo esa vista
        else if (arg == "--modo" && i + 1 < argc) benchMode = argv[++i];
        else if (arg == "--andar" && i + 1 < argc) benchSpeed = float(std::atof(argv[++i]));
        else if (arg == "--senalar" && i + 2 < argc) {
            pointX = float(std::atof(argv[++i]));
            pointY = float(std::atof(argv[++i]));
        } else if (arg == "--fotogramas" && i + 1 < argc) benchFrames = std::max(10, std::atoi(argv[++i]));
        else if (arg == "--farolillos" && i + 1 < argc) {
            lanternCount = std::clamp(std::atoi(argv[++i]), 0, 1000);
            lanternsOn = true;
        } else if (arg == "--bench") {
            // Benchmark: vistas fijas, animación determinista, sin vsync. Imprime los tiempos
            // medios de la GPU y guarda una imagen de cada vista (para comprobar que una
            // optimización no cambia el resultado) en la carpeta indicada.
            bench = true;
            vsync = false;
            if (i + 1 < argc && argv[i + 1][0] != '-') benchDir = argv[++i];
        }
    }
    return true;
}

bool App::init(int argc, char** argv) {
    if (!cfg.parse(argc, argv)) return false;
    std::string err;
    auto fail = [&]() {
        std::fprintf(stderr, "Error: %s\n", err.c_str());
        return false;
    };
    if (!vk.init("Raytracer GPU", kWinW, kWinH, cfg.vsync, !cfg.bench, err)) return fail();
    // Lo primero, poder dibujar la pantalla de carga.
    if (!overlay.init(vk, err)) return fail();
    if (!ui.init(vk, err)) return fail();
    blank = vk.createImage(16, 9, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    bool ok = false;
    background("Raytracer GPU", "Arrancando", false, [&] {
        ok = dlss.init(vk, err);
        dlss.setPreset(cfg.preset);
        ok = ok && dlss.configure(outW, outH, cfg.dlssMode, err) && renderer.init(vk, dlss.renderWidth(), dlss.renderHeight(), err);
        if (ok) addCommonMeshes(renderer.meshes(), RT_ASSETS_DIR "/teapot.obj", cfg.paths.center, teapot);
    });
    if (!ok) return fail();
    commonMeshes = renderer.meshes().count();
    if (teapot.triangleCount()) { // como instancias, por el mundo infinito
        setSceneMesh(&teapot);
        setGridTeapots(0.5f);
    }
    scenarios = makeScenarios(cfg.paths);
    for (const auto& s : scenarios) clockIn.push_back(s->info().clock);
    if (!cfg.firstScenario.empty()) {
        const int n = findScenario(scenarios, cfg.firstScenario);
        if (n < 0) std::fprintf(stderr, "Aviso: no hay ningún escenario «%s»\n", cfg.firstScenario.c_str());
        else current = n;
    }
    if (!taa.init(vk, err)) return fail();
    taa.setInputs(renderer.color(), renderer.motion());
    if (!bloom.init(vk, err)) return fail();
    if (!lens.init(vk, err)) return fail();
    return true;
}

// Con DLSS, él decide la resolución de render; sin DLSS se renderiza directamente a la
// resolución de salida.
void App::reconfigure() {
    std::string err;
    if (cfg.aa == AaMode::Dlss) {
        if (!dlss.configure(outW, outH, cfg.dlssMode, err)) std::fprintf(stderr, "%s\n", err.c_str());
        renderer.resize(dlss.renderWidth(), dlss.renderHeight());
    } else {
        renderer.resize(outW, outH);
    }
    taa.setInputs(renderer.color(), renderer.motion());
}

void App::handleKey(int k, bool& reset) {
    Settings& s = cfg;
    switch (k) {
        case SDLK_p: s.paused = !s.paused; return;
        case SDLK_o: s.ao = !s.ao; return;
        case SDLK_b: s.normalMaps = !s.normalMaps; return;
        case SDLK_F1: s.panelOpen = !s.panelOpen; return;
        case SDLK_h: s.helpOpen = !s.helpOpen; return;
        case SDLK_m: s.sea = !s.sea; break;
        case SDLK_n:
            if (s.look.clock) { // con el reloj, el tiempo corre hasta la noche (o hasta la tarde)
                hourTarget = isDark() ? 17.0f : 22.5f;
                return;
            }
            s.night = !s.night;
            break;
        case SDLK_c: s.clockRuns = !s.clockRuns; s.look.clock = true; return;
        case SDLK_r: s.restir = !s.restir; break;
        case SDLK_g: s.gi = !s.gi; break;
        case SDLK_TAB:
            // Los que usan modelos aparte sólo entran en la rueda si están en el disco.
            for (size_t k = 1; k <= scenarios.size(); ++k)
                if (const size_t n = (size_t(current) + k) % scenarios.size(); scenarios[n]->available()) {
                    enterScenario(int(n));
                    break;
                }
            break;
        case SDLK_f: s.lanternsOn = !s.lanternsOn; break;
        case SDLK_l:
            s.preset = DlssPreset((int(s.preset) + 1) % 3);
            dlss.setPreset(s.preset);
            if (s.aa == AaMode::Dlss) reconfigure();
            break;
        case SDLK_t: {
            const float r = gridTeapots();
            setGridTeapots(r < 0.25f ? 0.5f : r < 0.75f ? 1.0f : 0.0f);
            break;
        }
        case SDLK_v: {
            const float d = viewDistance();
            setViewDistance(d < 120.0f ? 160.0f : d < 240.0f ? 320.0f : 80.0f);
            return;
        }
        case SDLK_SPACE:
            s.aa = AaMode((int(s.aa) + 1) % 4);
            reconfigure();
            break;
        case SDLK_MINUS: case SDLK_KP_MINUS: case SDLK_PLUS: case SDLK_EQUALS: case SDLK_KP_PLUS: {
            const bool smaller = (k == SDLK_MINUS || k == SDLK_KP_MINUS);
            s.outIndex = std::clamp(s.outIndex + (smaller ? 1 : -1), 0, 4);
            outH = uint32_t(kOutHeights[s.outIndex]);
            outW = (uint32_t(float(outH) * aspect) + 1) & ~1u;
            reconfigure();
            break;
        }
        default:
            if (k >= SDLK_1 && k <= SDLK_5) {
                s.dlssMode = DlssMode(k - SDLK_1);
                reconfigure();
                break;
            }
            return; // otra tecla: nada
    }
    reset = true; // lo que cambia la imagen invalida la historia (DLSS, TAA, ReSTIR, GI)
}

void App::background(const char* name, const char* step, bool draw, const std::function<void()>& work) {
    loadingFrame(name, 0, step);
    std::atomic<bool> done{false};
    std::thread worker([&] {
        work();
        done = true;
    });
    // Cuánto va a tardar no se sabe: la barra avanza cada vez más despacio.
    for (const auto t0 = std::chrono::steady_clock::now(); !done;) {
        if (draw) {
            loadingFrame(name, 1.0f - std::exp(-0.05f * std::chrono::duration<float>(std::chrono::steady_clock::now() - t0).count()), step);
            continue;
        }
        SDL_Event e;
        while (SDL_PollEvent(&e))
            if (e.type == SDL_QUIT || (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE)) quitAfterLoading = true;
        SDL_Delay(10);
    }
    worker.join();
}

// Un fotograma de la pantalla de carga, sobre la última imagen que hubiera.
void App::loadingFrame(const char* name, float progress, const char* step) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        ui.event(e);
        if (e.type == SDL_QUIT || (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE)) quitAfterLoading = true;
    }
    if (cfg.bench) {
        SDL_Delay(10);
        return;
    }
    ui.begin();
    ui.loadingScreen(name, progress, quitAfterLoading ? "Cerrando en cuanto termine este paso" : step);
    uint32_t idx;
    if (!vk.beginFrame(idx)) {
        ui.discard();
        return;
    }
    VkCommandBuffer cmd = vk.frame().cmd;
    const Image* back = anyFrame ? &bloom.output() : &blank;
    if (!anyFrame) { // todavía no hay ninguna imagen: negro
        VkContext::imageBarrier(cmd, blank.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        const VkClearColorValue black{};
        const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cmd, blank.image, VK_IMAGE_LAYOUT_GENERAL, &black, 1, &all);
    }
    overlay.present(cmd, *back, vk.swapchainImage(idx), vk.swapchainExtent(), [this](VkCommandBuffer c, const Image& target) { ui.draw(c, target); });
    vk.endFrame(idx);
}

// Mete un escenario en la tarjeta. Sólo cabe uno grande a la vez: el que hubiera se suelta.
bool App::loadScenario(Scenario& s) {
    if (s.loaded) return true;
    MeshLibrary& meshes = renderer.meshes();
    if (s.heavy()) {
        layer.reset();
        for (const auto& other : scenarios) {
            other->unload();
            other->loaded = false;
        }
        meshes.keepFirst(commonMeshes);
    }
    SceneLoader loader(meshes, [this](const char* title, float progress, const char* step) { loadingFrame(title, progress, step); },
                       [this](std::string& e) { return renderer.prepare(RayProgram::City, e); });
    std::string err;
    const RayProgram program = s.info().program;
    bool ready = renderer.ready(program) || program == RayProgram::City; // (la ciudad lo compila mientras carga lo suyo)
    if (!ready) background(s.info().title, "Compilando el sombreado (sólo la primera vez)", true, [&] { ready = renderer.prepare(program, err); });
    s.loaded = ready && s.load(loader, err);
    if (!err.empty()) std::fprintf(stderr, "Aviso: %s\n", err.c_str());
    if (!s.loaded) { // lo que hubiera subido a medias, fuera
        s.unload();
        if (s.heavy()) meshes.keepFirst(commonMeshes);
    }
    return s.loaded;
}

void App::enterScenario(int n, bool newView) {
    if (!loadScenario(*scenarios[size_t(n)])) {
        n = 0;
        loadScenario(*scenarios[0]);
    }
    clockIn[size_t(current)] = cfg.look.clock;
    cfg.look.clock = clockIn[size_t(n)];
    current = n;
    selected = 0;
    if (!newView) return;
    fly = FlyCamera{};
    scenario().start(fly, cfg.look, cfg.night);
}

bool App::isDark() const { return Atmosphere::sunAt(cfg.look.hour).y < -0.035f; } // cuando se encienden las luces

// Cuánto se cierra el diafragma al salir del estudio: mucho de día, y menos cuanto más de noche.
float App::outdoorExposure(const Look& l) {
    if (!l.clock) return -2.3f;
    const float dark = std::clamp((-0.03f - Atmosphere::sunAt(l.hour).y) / 0.13f, 0.0f, 1.0f);
    // Con el sol bajo casi todo el jardín está en sombra: se abre un poco, como haría cualquiera con su cámara.
    const float s = Atmosphere::sunAt(l.hour).y;
    const float low = std::clamp((0.42f - s) / 0.36f, 0.0f, 1.0f) * std::clamp((s + 0.07f) / 0.10f, 0.0f, 1.0f);
    return -2.15f + 0.70f * low + 0.95f * dark;
}

// Al salir al jardín, como el ojo: en un segundo se acostumbra a una luz mucho más fuerte.
void App::adaptTo(const Vec3& eye, float follow, Look& look) {
    const bool outside = scenario().outside(eye);
    adapted += ((outside ? outdoorExposure(look) : 0.0f) - adapted) * follow;
    outsideNow += ((outside ? 1.0f : 0.0f) - outsideNow) * follow;
    look.inRoom = 1.0f - outsideNow;
    look.exposure += adapted;
}

// El reloj: a su paso, o deprisa hacia la hora pedida.
void App::runClock(float dt, float simDt) {
    float& hour = cfg.look.hour;
    if (hourTarget >= 0) {
        const float left = std::fmod(hourTarget - hour + 24.0f, 24.0f), step = std::min(dt, 0.1f) * 2.6f;
        if (left <= step || left > 23.9f) {
            hour = hourTarget;
            hourTarget = -1;
        } else {
            hour = std::fmod(hour + step, 24.0f);
        }
    } else if (cfg.clockRuns && !cfg.paused) {
        hour = std::fmod(hour + simDt * 24.0f / (60.0f * cfg.dayMinutes), 24.0f);
    }
}

void App::openScene(const std::string& path, bool& reset) {
    std::string err;
    if (!loadScene(path, document, err)) {
        sceneMessage = err;
        std::fprintf(stderr, "Aviso: %s\n", err.c_str());
        return;
    }
    const Environment& e = document.environment;
    if (const int n = findScenario(scenarios, e.scenario); n >= 0 && n != current) enterScenario(n);
    cfg.night = e.night;
    cfg.look.clock = e.clock;
    cfg.look.hour = e.hour;
    cfg.look.city = e.city;
    selected = 0;
    sceneMessage = "Abierta: " + path;
    reset = true;
}

bool App::renderFrame(const FrameInput& in, bool reset) {
    uint32_t idx;
    if (!vk.beginFrame(idx)) return false;
    VkCommandBuffer cmd = vk.frame().cmd;
    renderer.record(cmd, vk.slot(), in);
    const Image* out = &renderer.color();
    if (cfg.aa == AaMode::Dlss) {
        // DLSS espera el jitter con el signo contrario al desplazamiento del rayo.
        dlss.evaluate(cmd, renderer.color(), renderer.depth(), renderer.motion(), -in.jitterX, -in.jitterY, reset);
        out = &dlss.output();
    } else if (cfg.aa == AaMode::NativeTaa) {
        out = &taa.record(cmd, reset);
    }
    const ScenarioInfo& info = in.scenario->info();
    Look finish = in.look;
    in.scenario->grade(finish, in.night);
    if (info.camera || finish.camera) {
        // Dónde cae el sol en la imagen, para sus rayos. De noche no hay.
        CameraPass::Sun sun;
        const Vec3 d = renderer.currentSun();
        const Camera& c = in.camera;
        const float z = dot(d, c.forward);
        if (z > 0.05f && !in.night && d.y > -0.02f) {
            sun.x = 0.5f + 0.5f * dot(d, c.right) / (z * c.tanHalfFovY * c.aspect);
            sun.y = 0.5f - 0.5f * dot(d, c.up) / (z * c.tanHalfFovY);
            const float away = std::max({std::fabs(sun.x - 0.5f) - 0.5f, std::fabs(sun.y - 0.5f) - 0.5f, 0.0f}); // fuera de cuadro se apagan poco a poco
            sun.strength = std::clamp(1.0f - away / 0.55f, 0.0f, 1.0f);
        }
        const float dt = std::clamp(in.scene.ocean.time - in.prevScene.ocean.time, 0.004f, 0.1f);
        out = &lens.record(cmd, vk.slot(), *out, finish, std::exp2(finish.exposure), dt, reset, sun);
    }
    out = &bloom.record(cmd, vk.slot(), *out, info.program != RayProgram::Outdoor, finish, in.frameIndex);
    renderer.markPostProcessDone(cmd);
    overlay.present(cmd, *out, vk.swapchainImage(idx), vk.swapchainExtent(),
                    [this](VkCommandBuffer c, const Image& target) {
                        if (!cfg.bench) ui.draw(c, target);
                    });
    vk.endFrame(idx);
    anyFrame = true;
    return true;
}

int App::run() {
    if (cfg.bench) return runBenchmark();
    bool running = true, reset = true;
    enterScenario(current);
    if (!cfg.sceneFile.empty()) openScene(cfg.sceneFile, reset);
    Camera prevCam = fly.toCamera(aspect);
    float t = 0.0f;
    int frame = 0;
    auto last = std::chrono::steady_clock::now();
    double fpsAccum = 0;
    int fpsFrames = 0;

    while (running && !quitAfterLoading) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ui.event(e);
            const bool mouse = e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEWHEEL || e.type == SDL_MOUSEBUTTONDOWN;
            if ((mouse && ui.wantsMouse()) || (e.type == SDL_KEYDOWN && ui.wantsKeyboard())) continue; // es para el panel
            if (e.type == SDL_QUIT) running = false;
            if (e.type == SDL_MOUSEMOTION && (e.motion.state & SDL_BUTTON_LMASK))
                fly.look(float(e.motion.xrel), float(e.motion.yrel));
            if (e.type == SDL_MOUSEWHEEL) fly.zoom(float(e.wheel.y));
            if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_RIGHT) { // qué hay ahí
                int w = 1, h = 1;
                SDL_GetWindowSize(vk.window, &w, &h);
                pickX = float(e.button.x) / float(w);
                pickY = float(e.button.y) / float(h);
            }
            if (e.type != SDL_KEYDOWN) continue;
            if (e.key.keysym.sym == SDLK_ESCAPE) running = false;
            else handleKey(e.key.keysym.sym, reset);
        }
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::min(std::chrono::duration<float>(now - last).count(), 1.0f); // (tras una carga, no cuenta)
        last = now;
        const float simDt = cfg.paused ? 0.0f : std::min(dt, 0.1f);
        t += simDt;
        frameMs[frameMsAt] = dt * 1000.0f;
        frameMsAt = (frameMsAt + 1) % int(std::size(frameMs));
        ui.begin();
        buildPanel(reset);
        if (!ui.wantsKeyboard()) fly.update(SDL_GetKeyboardState(nullptr), std::min(dt, 0.1f));

        FrameInput in;
        in.camera = fly.toCamera(aspect);
        in.prevCamera = prevCam;
        prevCam = in.camera;
        in.scene = Scene::at(t, cfg.sea);
        in.prevScene = Scene::at(t - simDt, cfg.sea);
        in.viewDist = viewDistance();
        if (cfg.aa == AaMode::Dlss || cfg.aa == AaMode::NativeTaa) {
            // DLSS y TAA necesitan que el rayo de cada píxel caiga en un sitio distinto en cada
            // fotograma (jitter Halton(2,3)); así, al acumular, se ve el píxel entero.
            const int i = (frame % 32) + 1;
            in.jitterX = halton(i, 2) - 0.5f;
            in.jitterY = halton(i, 3) - 0.5f;
        }
        // Huella de filtrado de texturas: al tamaño del píxel de salida.
        in.footprint = float(renderer.width()) / float(outW);
        in.samplesPerPixel = cfg.aa == AaMode::NativeSsaa4 ? 4 : 1;
        in.night = cfg.night;
        in.ambientOcclusion = cfg.ao;
        in.normalMaps = cfg.normalMaps;
        in.restir = cfg.restir;
        in.gi = cfg.gi;
        in.lanterns = cfg.lanternsOn ? cfg.lanternCount : 0;
        in.scenario = &scenario();
        in.layer = &layer;
        in.hidden = &document.hidden();
        in.hiddenVersion = document.hiddenRevision();
        in.pickX = pickX;
        in.pickY = pickY;
        pickX = pickY = -1;
        in.resetHistory = reset;
        if (cfg.look.clock) {
            runClock(dt, simDt);
            in.night = isDark();
        }
        in.look = cfg.look;
        adaptTo(fly.pos, reset ? 1.0f : 1.0f - std::exp(-2.5f * std::min(dt, 0.1f)), in.look);
        in.frameIndex = frame++;

        updateHud();
        if (!renderFrame(in, reset)) {
            ui.discard();
            continue;
        }
        reset = false;
        if (const auto hit = renderer.takePick()) selected = hit->object;
        applyPending(reset);

        fpsAccum += dt;
        if (++fpsFrames == 30) {
            char title[320];
            std::snprintf(title, sizeof title,
                          "Raytracer GPU | %s | render %ux%u -> %ux%u | %zu instancias | %.1f fps | GPU: TLAS %.2f ms, "
                          "rayos %.2f ms, suavizado %.2f ms | CPU instancias %.2f ms",
                          cfg.aa == AaMode::Dlss ? dlssModeName(cfg.dlssMode) : aaName(cfg.aa), renderer.width(),
                          renderer.height(), outW, outH, renderer.lastInstanceCount(), fpsFrames / fpsAccum,
                          renderer.gpuTlasMs(), renderer.gpuRaysMs(), renderer.gpuPostMs(), renderer.cpuInstanceMs());
            shownFps = float(fpsFrames / fpsAccum);
            SDL_SetWindowTitle(vk.window, title);
            std::printf("%s\n", title);
            fpsAccum = 0;
            fpsFrames = 0;
        }
    }
    return 0;
}

void App::destroy() {
    layer.reset();
    scenarios.clear(); // sus lotes viven en la tarjeta
    ui.destroy();
    vk.destroyImage(blank);
    overlay.destroy();
    bloom.destroy();
    lens.destroy();
    taa.destroy();
    renderer.destroy();
    dlss.destroy();
    vk.destroy();
}
