#include "app.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <thread>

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
    centerModel = RT_ASSETS_DIR "/carconcept/CarConcept.glb";
    interiorScene = RT_ASSETS_DIR "/garaje/garaje.glb";
    pavilionModel = RT_ASSETS_DIR "/pabellon/pabellon.glb";
    cityFolder = RT_ASSETS_DIR "/ciudad";
    studyScene = RT_ASSETS_DIR "/estudio/estudio.glb";
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--no-vsync") vsync = false;
        else if (arg == "--centro" && i + 1 < argc) centerModel = argv[++i];
        else if (arg == "--restir") restir = true;
        else if (arg == "--sin-restir") restir = false;
        else if (arg == "--sin-gi") gi = false;
        else if (arg == "--escenario" && i + 1 < argc) {
            const std::string name = argv[++i];
            scenario = name == "valle" ? 1 : name == "garaje" || name == "interior" ? 2 : name == "pabellon" ? 3 : name == "estudio" ? 4 : name == "ciudad" ? 5 : 0;
        } else if (arg == "--interior" && i + 1 < argc) {
            interiorScene = argv[++i];
            scenario = 2;
        }
        else if (arg == "--estudio" && i + 1 < argc) {
            studyScene = argv[++i];
            scenario = 4;
        }
        else if (arg == "--pabellon" && i + 1 < argc) {
            pavilionModel = argv[++i];
            scenario = 3;
        }
        else if (arg == "--vista" && i + 1 < argc) benchView = argv[++i]; // benchmark: sólo esa vista
        else if (arg == "--modo" && i + 1 < argc) benchMode = argv[++i];
        else if (arg == "--fotogramas" && i + 1 < argc) benchFrames = std::max(10, std::atoi(argv[++i]));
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
    if (!vk.init("Raytracer GPU", kWinW, kWinH, cfg.vsync, err)) return fail();
    if (!dlss.init(vk, err)) return fail();
    dlss.setPreset(cfg.preset);
    if (!dlss.configure(outW, outH, cfg.dlssMode, err)) return fail();
    if (!renderer.init(vk, dlss.renderWidth(), dlss.renderHeight(), err)) return fail();
    // La tetera: en el centro de la plaza y, como instancias, por el mundo infinito.
    if (teapot.load(RT_ASSETS_DIR "/teapot.obj", err)) {
        setSceneMesh(&teapot);
        setGridTeapots(0.5f);
        renderer.setMesh(teapot);
        std::printf("Malla: %zu triángulos (un único BLAS para todas las teteras)\n", teapot.triangleCount());
    } else {
        std::fprintf(stderr, "Aviso: %s (sigo sin teteras)\n", err.c_str());
    }
    // El coche, en el centro de la plataforma, con sus materiales y texturas.
    err.clear();
    if (centerMesh.load(cfg.centerModel, err)) {
        std::string texErr;
        renderer.setCenterModel(centerMesh, texErr);
        if (!texErr.empty()) std::fprintf(stderr, "Aviso: %s", texErr.c_str());
        std::printf("Centro: %s (%zu triángulos, %zu materiales)\n", cfg.centerModel.c_str(), centerMesh.triangleCount(),
                    centerMesh.materials().size());
    } else {
        std::fprintf(stderr, "Aviso: %s (en el centro, la tetera)\n", err.c_str());
    }
    if (!taa.init(vk, err)) return fail();
    taa.setInputs(renderer.color(), renderer.motion());
    if (!bloom.init(vk, err)) return fail();
    if (!lens.init(vk, err)) return fail();
    if (!overlay.init(vk, err)) return fail();
    if (!ui.init(vk, err)) return fail();
    blank = vk.createImage(16, 9, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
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
            for (int n = s.scenario + 1;; ++n)
                if (scenarioAvailable(n % kScenarioCount)) {
                    enterScenario(n % kScenarioCount);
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

// Suelta el escenario grande que hubiera (al entrar en otro que también lo es).
void App::releaseScenes() {
    renderer.releaseScenes();
    interiorLoaded[0] = interiorLoaded[1] = pavilionLoaded = cityLoaded = false;
}

// La carga de un escenario grande: leer el archivo y descomprimir sus texturas va en otro hilo, y mientras
// la ventana sigue viva con una barra de progreso. Subirlo a la tarjeta tiene que hacerse aquí, pero entre
// textura y textura también se dibuja.
bool App::loadScene(const std::string& path, const char* name, std::string& err,
                    const std::function<bool(const Mesh&, const std::vector<Mesh>&, std::string&)>& upload, const std::vector<std::string>& moulds) {
    const auto t0 = std::chrono::steady_clock::now();
    Mesh mesh; // sólo hace falta mientras se sube
    mesh.gpuOnly = true;
    std::atomic<int> done{0}, total{0};
    std::atomic<bool> finished{false};
    bool ok = false;
    std::vector<Mesh> parts(moulds.size());
    std::thread worker([&] {
        ok = mesh.load(path, err);
        std::atomic<size_t> next{0};
        std::vector<std::thread> readers;
        for (int k = 0; k < 6 && ok; ++k)
            readers.emplace_back([&] {
                for (size_t i; (i = next++) < parts.size();) {
                    std::string e;
                    parts[i].gpuOnly = true;
                    if (!parts[i].load(path.substr(0, path.rfind('.')) + "_" + moulds[i] + ".glb", e)) std::fprintf(stderr, "Aviso: %s\n", e.c_str());
                }
            });
        for (std::thread& t : readers) t.join();
        if (ok) {
            std::vector<const Mesh*> all{&mesh};
            for (const Mesh& m : parts) all.push_back(&m);
            renderer.meshes().decodeTextures(all, done, total);
        }
        finished = true;
    });
    // Cuánto tarda en leerse el archivo no se sabe de antemano: se estima por su tamaño.
    std::error_code ec;
    const double guess = 0.4 + double(std::filesystem::file_size(path, ec)) / 350e6;
    while (!finished) {
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const float read = 0.5f * float(1.0 - std::exp(-1.6 * t / guess));
        loadingFrame(name, total ? 0.5f + 0.25f * float(done) / float(total) : read, total ? "Preparando texturas" : "Leyendo el modelo");
    }
    worker.join();
    size_t triangles = mesh.triangleCount();
    for (const Mesh& m : parts) triangles += m.triangleCount();
    if (!ok || !renderer.fits(triangles, err)) return false;
    int uploaded = 0;
    auto last = std::chrono::steady_clock::now();
    renderer.meshes().onProgress = [&] {
        ++uploaded;
        const auto now = std::chrono::steady_clock::now();
        if (now - last < std::chrono::milliseconds(30)) return;
        last = now;
        loadingFrame(name, 0.75f + 0.25f * std::min(1.0f, float(uploaded) / float(std::max(1, int(total)))), "Subiendo a la tarjeta");
    };
    loadingFrame(name, 0.75f, "Subiendo a la tarjeta");
    ok = upload(mesh, parts, err);
    renderer.meshes().onProgress = nullptr;
    std::printf("%s: %s (%zu triángulos, %zu materiales) en %.1f s\n", name, path.c_str(), triangles, mesh.materials().size(),
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    return ok;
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

bool App::loadInterior(int which) {
    SceneLights& L = interiorLights[which];
    if (!interiorLoaded[which]) {
        releaseScenes();
        const std::string& path = which ? cfg.studyScene : cfg.interiorScene;
        std::string err;
        L = SceneLights{};
        L.loadCopies(std::filesystem::path(path).replace_extension(".copias").string());
        interiorLoaded[which] = L.load(std::filesystem::path(path).replace_extension(".luces").string(), err) &&
                                loadScene(path, which ? "El estudio" : "El garaje", err,
                                          [&](const Mesh& mesh, const std::vector<Mesh>& parts, std::string& e) { return renderer.setInterior(which, mesh, parts, e); }, L.moulds);
        if (!err.empty()) std::fprintf(stderr, "Aviso: %s\n", err.c_str());
    }
    if (interiorLoaded[which]) renderer.useInteriorLights(L);
    return interiorLoaded[which];
}

bool App::loadPavilion() {
    if (pavilionLoaded) return true;
    releaseScenes();
    std::string err;
    pavilionLoaded = loadScene(cfg.pavilionModel, "El pabellón", err, [&](const Mesh& mesh, const std::vector<Mesh>&, std::string& e) { return renderer.setPavilion(mesh, e); });
    if (!err.empty()) std::fprintf(stderr, "Aviso: %s\n", err.c_str());
    return pavilionLoaded;
}

// La ciudad no se lee de un archivo: sus moldes se modelan al entrar (y las piezas escaneadas, de su carpeta).
bool App::loadCity() {
    if (!cityLoaded) {
        releaseScenes();
        const auto t0 = std::chrono::steady_clock::now();
        std::string err;
        CityCatalog catalog;
        CityMeshes parts;
        std::atomic<int> made{0}, done{0}, total{0};
        std::atomic<bool> finished{false}, compiled{false};
        bool ok = false, shader = false;
        std::string shaderErr;
        std::thread compiler([&] {
            shader = renderer.prepareCity(shaderErr);
            compiled = true;
        });
        std::thread worker([&] {
            ok = buildCityMoulds(cfg.cityFolder, cfg.centerModel, catalog, parts, made, err);
            if (ok) {
                std::vector<const Mesh*> all{&parts.materials};
                for (size_t i = 0; i < parts.meshes.size(); ++i)
                    if (parts.own[i]) all.push_back(&parts.meshes[i]);
                renderer.meshes().decodeTextures(all, done, total);
            }
            finished = true;
        });
        while (!finished)
            loadingFrame("La ciudad", total ? 0.35f + 0.4f * float(done) / float(total) : 0.35f * std::min(1.0f, float(made) / 125.0f), total ? "Preparando texturas" : "Modelando edificios");
        worker.join();
        while (!compiled) loadingFrame("La ciudad", 0.76f, "Compilando el sombreado (sólo la primera vez)");
        compiler.join();
        err += shaderErr;
        ok = ok && shader;
        std::printf("La ciudad: preparada en %.1f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        size_t triangles = 0;
        for (const Mesh& m : parts.meshes) triangles += m.triangleCount();
        if (ok && renderer.fits(triangles, err)) {
            loadingFrame("La ciudad", 0.78f, "Subiendo a la tarjeta");
            const size_t n = parts.meshes.size();
            cityLoaded = renderer.setCity(std::move(catalog), parts, err);
            std::printf("La ciudad: %zu moldes (%zu triángulos) en %.1f s\n", n, triangles, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        }
        if (!err.empty()) std::fprintf(stderr, "Aviso: %s\n", err.c_str());
        cityLights.sunDir = normalize(Vec3(0.55f, 0.62f, 0.42f));
        cityLights.sun = Vec3(8.0f, 7.3f, 6.3f);
        cityLights.sunRadius = 0.0030f; // algo menor que el de verdad: con un rayo por píxel, la penumbra entre hojas era puro grano
    }
    if (cityLoaded) renderer.useInteriorLights(cityLights);
    return cityLoaded;
}

void App::enterScenario(int n) {
    if (n == 5 && !loadCity()) n = 0;
    if (n == 2 && !loadInterior(0)) n = 0;
    if (n == 4 && !loadInterior(1)) n = 0;
    if (n == 3 && !loadPavilion()) n = 0;
    const bool camera = n >= 2 || cfg.scenario >= 2;
    // Cada escenario recuerda si va con el reloj. En el estudio, de fábrica.
    clockIn[cfg.scenario] = cfg.look.clock;
    cfg.look.clock = clockIn[n];
    cfg.scenario = n;
    if (!camera) return; // del mar al valle: el mismo sitio
    fly = FlyCamera{};
    if (n == 2 || n == 4) {
        const SceneLights& L = interiorLights[n == 4 ? 1 : 0];
        fly.minY = 0.2f;
        if (L.hasCamera) {
            fly.pos = L.camPos;
            fly.lookToward(L.camDir);
            fly.fov = L.camFov;
        }
    } else if (n == 5) { // en el paseo marítimo, con los hoteles a un lado y las palmeras al otro
        fly.pos = Vec3(-1.4f, 1.55f, 44.0f);
        fly.yaw = -1.85f;
        fly.pitch = 0.0f;
        fly.minY = 0.4f;
        fly.maxY = 600.0f;
        if (static bool first = true; first) { // de fábrica, por la mañana: el sol sale por el mar y da en las fachadas
            first = false;
            if (cfg.look.hour == Look{}.hour) cfg.look.hour = 10.4f;
        }
    } else if (n == 3) {
        // Desde la carretera, con el camino y la entrada a la izquierda y la terraza a la derecha.
        fly.pos = Vec3(-11.2f, 4.3f, 37.0f);
        fly.yaw = -1.10f;
        fly.pitch = -0.05f;
        fly.minY = 0.4f;
        cfg.night = false; // se llega al atardecer; N, de noche
    } else {
        // Mirando la plataforma con algo de altura, desde dentro de la plaza (a 7.5 del centro):
        // el mundo infinito la deja libre, así que no puede haber una esfera encima de la cámara.
        fly.pos = Vec3(11.5f, 4.0f, 3.4f);
        fly.yaw = 3.43f;
        fly.pitch = -0.22f;
    }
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

bool App::scenarioAvailable(int n) const {
    const std::string* model[kScenarioCount] = {nullptr, nullptr, &cfg.interiorScene, &cfg.pavilionModel, &cfg.studyScene, &cfg.cityFolder};
    return !model[n] || std::filesystem::exists(*model[n]);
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
    Look finish = in.look;
    if (in.scenario == 5 && finish.curve == 0) {
        finish.curve = 4;
        finish.exposure += in.night ? 0.15f : 0.72f; // la AgX sale más oscura que la ACES
    }
    if (in.scenario == 5) {
        finish.vignette = std::max(finish.vignette, 0.16f);
        finish.glow *= in.night ? 1.5f : 0.8f; // de noche brillan las lámparas; de día, el sol ya basta
        finish.grain = std::max(finish.grain, 0.5f);
        if (in.night) finish.autoExposure *= 0.35f; // la noche tiene que seguir siendo noche
    }
    if (in.scenario == 5 || finish.camera) {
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
    out = &bloom.record(cmd, vk.slot(), *out, in.scenario == 2 || in.scenario == 4 || in.scenario == 5, finish, in.frameIndex);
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
    const int first = cfg.scenario;
    cfg.scenario = 2; // para que coloque la cámara también en los de fuera
    enterScenario(first);
    Camera prevCam = fly.toCamera(aspect);
    bool running = true, reset = true;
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
        in.scenario = cfg.scenario;
        in.resetHistory = reset;
        // El reloj: a su paso, o deprisa hacia la hora pedida.
        if (cfg.look.clock) {
            if (hourTarget >= 0) {
                const float left = std::fmod(hourTarget - cfg.look.hour + 24.0f, 24.0f), step = std::min(dt, 0.1f) * 2.6f;
                if (left <= step || left > 23.9f) {
                    cfg.look.hour = hourTarget;
                    hourTarget = -1;
                } else {
                    cfg.look.hour = std::fmod(cfg.look.hour + step, 24.0f);
                }
            } else if (cfg.clockRuns && !cfg.paused) {
                cfg.look.hour = std::fmod(cfg.look.hour + simDt * 24.0f / (60.0f * cfg.dayMinutes), 24.0f);
            }
            in.night = isDark();
        }
        in.look = cfg.look;
        // Al salir al jardín, como el ojo: en un segundo se acostumbra a una luz mucho más fuerte.
        const bool outside = cfg.scenario == 5 || (cfg.scenario == 4 && !interiorLights[1].inside(fly.pos));
        const float target = outside ? outdoorExposure(cfg.look) : 0.0f;
        adapted += (target - adapted) * (reset ? 1.0f : 1.0f - std::exp(-2.5f * std::min(dt, 0.1f)));
        outsideNow += ((outside ? 1.0f : 0.0f) - outsideNow) * (reset ? 1.0f : 1.0f - std::exp(-2.5f * std::min(dt, 0.1f)));
        in.look.inRoom = cfg.scenario >= 4 ? 1.0f - outsideNow : 1.0f;
        in.look.exposure += adapted;
        in.frameIndex = frame++;

        updateHud();
        if (!renderFrame(in, reset)) {
            ui.discard();
            continue;
        }
        reset = false;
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
