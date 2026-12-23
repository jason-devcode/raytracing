// Raytracer por GPU (versión 2): todo el render en la GPU con los RT cores, y DLSS sobre
// las imágenes que deja el shader, sin pasar nunca por la CPU.
//
// Teclas (las mismas que la versión CPU, salvo Espacio):
//   W A S D  moverse (Shift = correr)   Q / E  bajar / subir
//   flechas / ratón (arrastrar)  mirar
//   Espacio  modo de suavizado: DLSS / nativo (sin suavizar) / nativo + TAA / nativo + SSAA x4
//   1..5     modo DLSS: Ultra Perf, Perf, Balanced, Quality, DLAA
//   - / +    resolución de salida (1080p, 900p, 720p, 540p, 360p)
//   T        teteras en el mundo infinito: 0 % / 50 % / 100 %
//   V        distancia de visión: 80 / 160 / 320
//   N        día / noche
//   O        oclusión ambiental (RTAO) sí / no
//   H        desplegar / plegar el panel de atajos
//   M  mar / tablero   P  pausa   Esc  salir
#include "dlss_gpu.h"
#include "fly_camera.h"
#include "renderer.h"
#include "overlay.h"
#include "taa.h"
#include "vk_context.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>

// Formas de obtener la imagen final, para comparar con la tecla Espacio.
enum class AaMode { Dlss, Native, NativeTaa, NativeSsaa4 };
static const char* aaName(AaMode m) {
    switch (m) {
        case AaMode::Dlss: return "DLSS";
        case AaMode::Native: return "nativo";
        case AaMode::NativeTaa: return "nativo + TAA";
        case AaMode::NativeSsaa4: return "nativo + SSAA x4";
    }
    return "?";
}

// half (float de 16 bits) -> float, para leer la imagen RGBA16F de la GPU.
static float halfToFloat(uint16_t h) {
    const uint32_t sign = uint32_t(h >> 15) << 31, exp = (h >> 10) & 0x1f, man = h & 0x3ff;
    uint32_t bits;
    if (exp == 0) {
        if (man == 0) bits = sign;
        else { // subnormal
            float f = std::ldexp(float(man), -24);
            return (h >> 15) ? -f : f;
        }
    } else if (exp == 31) {
        bits = sign | 0x7f800000u | (man << 13);
    } else {
        bits = sign | ((exp + 112) << 23) | (man << 13);
    }
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

// Copia una imagen RGBA16F (en layout GENERAL) a la CPU y la guarda como PPM de 8 bits.
// Sólo para el benchmark: espera a que la GPU termine.
static bool saveImagePpm(VkContext& vk, const Image& img, const std::string& path) {
    vkDeviceWaitIdle(vk.device);
    const size_t bytes = size_t(img.width) * img.height * 8;
    Buffer buf = vk.createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    VkCommandBuffer cmd = vk.beginOneShot();
    VkContext::imageBarrier(cmd, img.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_ACCESS_TRANSFER_READ_BIT);
    VkBufferImageCopy r{};
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.imageExtent = {img.width, img.height, 1};
    vkCmdCopyImageToBuffer(cmd, img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf.buffer, 1, &r);
    VkContext::imageBarrier(cmd, img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    vk.endOneShot(cmd);
    const uint16_t* px = static_cast<const uint16_t*>(buf.mapped);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        vk.destroyBuffer(buf);
        return false;
    }
    std::fprintf(f, "P6\n%u %u\n255\n", img.width, img.height);
    std::vector<uint8_t> row(size_t(img.width) * 3);
    for (uint32_t y = 0; y < img.height; ++y) {
        for (uint32_t x = 0; x < img.width; ++x)
            for (int c = 0; c < 3; ++c) {
                float v = halfToFloat(px[(size_t(y) * img.width + x) * 4 + size_t(c)]);
                row[size_t(x) * 3 + size_t(c)] = uint8_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
            }
        std::fwrite(row.data(), 1, row.size(), f);
    }
    std::fclose(f);
    vk.destroyBuffer(buf);
    return true;
}

int main(int argc, char** argv) {
    const int winW = 1920, winH = 1080;
    bool vsync = true;
    bool bench = false;
    // R: ReSTIR para las sombras de las luces puntuales (un rayo de sombra en vez de uno por
    // luz). Activo por defecto; --sin-restir arranca con las sombras exactas.
    bool restir = true;
    bool gi = true;
    int scenario = 0; // Tab: 0 = el mar con la plataforma de mosaico, 1 = el valle (--escenario valle) // G: iluminación global (--sin-gi: luz ambiente constante + oclusión ambiental)
    std::string benchView;
    int lanternCount = 300;  // --farolillos N: cuántos farolillos pone la tecla F
    bool lanternsOn = false; // F: farolillos flotando en el mar (muchas luces)
    std::string benchDir;
    std::string centerModel = RT_ASSETS_DIR "/carconcept/CarConcept.glb"; // --centro otro.obj/.glb para cambiarlo
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--no-vsync") vsync = false;
        else if (arg == "--centro" && i + 1 < argc) centerModel = argv[++i];
        else if (arg == "--restir") restir = true;
        else if (arg == "--sin-restir") restir = false;
        else if (arg == "--sin-gi") gi = false;
        else if (arg == "--escenario" && i + 1 < argc) scenario = std::string(argv[++i]) == "valle" ? 1 : 0;
        else if (arg == "--vista" && i + 1 < argc) benchView = argv[++i]; // benchmark: sólo esa vista
        else if (arg == "--farolillos" && i + 1 < argc) {
            lanternCount = std::clamp(std::atoi(argv[++i]), 0, 1000);
            lanternsOn = true;
        }
        else if (arg == "--bench") {
            // Benchmark: vistas fijas, animación determinista, sin vsync. Imprime los tiempos
            // medios de la GPU y guarda una imagen de cada vista (para comprobar que una
            // optimización no cambia el resultado) en la carpeta indicada.
            bench = true;
            vsync = false;
            if (i + 1 < argc && argv[i + 1][0] != '-') benchDir = argv[++i];
        }
    }
    VkContext vk;
    std::string err;
    if (!vk.init("Raytracer GPU", winW, winH, vsync, err)) {
        std::fprintf(stderr, "Error: %s\n", err.c_str());
        return 1;
    }
    DlssGpu dlss;
    if (!dlss.init(vk, err)) {
        std::fprintf(stderr, "Error: %s\n", err.c_str());
        return 1;
    }

    // Estado de la salida: resolución y modo DLSS.
    const int outHeights[] = {1080, 900, 720, 540, 360};
    int outIndex = 0;
    uint32_t outW = winW, outH = winH;
    DlssMode mode = DlssMode::Performance;
    DlssPreset preset = DlssPreset::K;
    AaMode aa = AaMode::Dlss;
    if (!dlss.configure(outW, outH, mode, err)) {
        std::fprintf(stderr, "Error: %s\n", err.c_str());
        return 1;
    }
    GpuRenderer renderer;
    if (!renderer.init(vk, dlss.renderWidth(), dlss.renderHeight(), err)) {
        std::fprintf(stderr, "Error: %s\n", err.c_str());
        return 1;
    }
    // La tetera: en el centro de la plaza y, como instancias, por el mundo infinito.
    Mesh mesh;
    if (mesh.load(RT_ASSETS_DIR "/teapot.obj", err)) {
        setSceneMesh(&mesh);
        setGridTeapots(0.5f);
        renderer.setMesh(mesh);
        std::printf("Malla: %zu triángulos (un único BLAS para todas las teteras)\n", mesh.triangleCount());
    } else {
        std::fprintf(stderr, "Aviso: %s (sigo sin teteras)\n", err.c_str());
    }
    // El coche, en el centro de la plataforma, con sus materiales y texturas.
    Mesh centerMesh;
    err.clear();
    if (centerMesh.load(centerModel, err)) {
        std::string texErr;
        renderer.setCenterModel(centerMesh, texErr);
        if (!texErr.empty()) std::fprintf(stderr, "Aviso: %s", texErr.c_str());
        std::printf("Centro: %s (%zu triángulos, %zu materiales)\n", centerModel.c_str(), centerMesh.triangleCount(),
                    centerMesh.materials().size());
    } else {
        std::fprintf(stderr, "Aviso: %s (en el centro, la tetera)\n", err.c_str());
    }
    TaaPass taa;
    if (!taa.init(vk, err)) {
        std::fprintf(stderr, "Error: %s\n", err.c_str());
        return 1;
    }
    // Aplica un cambio de modo/resolución: con DLSS, él decide la resolución de render; sin
    // DLSS se renderiza directamente a la resolución de salida.
    auto reconfigure = [&]() {
        if (aa == AaMode::Dlss) {
            if (!dlss.configure(outW, outH, mode, err)) std::fprintf(stderr, "%s\n", err.c_str());
            renderer.resize(dlss.renderWidth(), dlss.renderHeight());
        } else {
            renderer.resize(outW, outH);
        }
        taa.setInputs(renderer.color(), renderer.motion());
    };
    taa.setInputs(renderer.color(), renderer.motion());
    Overlay overlay;
    if (!overlay.init(vk, err)) {
        std::fprintf(stderr, "Error: %s\n", err.c_str());
        return 1;
    }

    const float aspect = float(winW) / float(winH);
    if (bench) {
        struct View {
            const char* name;
            Vec3 pos;
            float yaw, pitch;
            bool night;
            int lanterns;
            int scenario = 0;
        };
        const View views[] = {{"plataforma", Vec3(11.5f, 4.0f, 3.4f), 3.43f, -0.22f, true, 0},
                              {"coche", Vec3(4.3f, 2.0f, 1.25f), 3.43f, -0.22f, true, 0},
                              {"mar_dia", Vec3(7.2f, 3.0f, 2.1f), 0.3f, -0.08f, false, 0},
                              // Muchas luces: los farolillos, vistos desde lo alto de la plataforma.
                              {"farolillos", Vec3(9.0f, 6.5f, 9.0f), 3.93f, -0.38f, true, lanternCount},
                              // La plataforma de día, con farolillos (para comparar la paleta de día).
                              {"dia", Vec3(9.0f, 3.2f, 9.0f), 3.93f, -0.18f, false, lanternCount},
                              // Las zonas techadas (pérgolas), de día: sombra bajo los techos.
                              {"techos", Vec3(6.5f, 2.2f, 0.0f), 3.6f, -0.12f, false, 0},
                              {"techos_noche", Vec3(6.5f, 2.2f, 0.0f), 3.6f, -0.12f, true, 0},
                              // El interior de la caseta, abierta hacia el centro.
                              {"caseta", Vec3(5.5f, 2.0f, 1.0f), 2.41f, -0.12f, false, 0},
                              // El valle (escenario 1), de día y de noche.
                              {"valle", Vec3(11.5f, 4.0f, 3.4f), 3.43f, -0.15f, false, 0, 1},
                              {"valle_noche", Vec3(11.5f, 4.0f, 3.4f), 3.43f, -0.15f, true, 0, 1},
                              // A ras de suelo, desde el prado, mirando la plataforma.
                              {"valle_suelo", Vec3(3.0f, 1.7f, 22.0f), 4.577f, -0.06f, false, 0, 1},
                              // De cerca, un cristal de cuarzo de la plataforma con el prado detrás.
                              {"cristales", Vec3(8.6f, 2.0f, 8.2f), 3.85f, -0.08f, false, 0, 1}};
        const AaMode modes[] = {AaMode::Dlss, AaMode::Native};
        const int warm = 60, measured = 300;
        if (!benchDir.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(benchDir, ec);
            if (ec) std::fprintf(stderr, "Aviso: no se pudo crear %s (sin imágenes)\n", benchDir.c_str());
        }
        bool quit = false;
        std::printf("\n%-11s %-7s %9s %9s %9s %9s %9s\n", "vista", "modo", "TLAS", "rayos", "post", "GPU tot",
                    "CPU inst");
        double sumRays[2] = {0, 0};
        for (const View& v : views) {
            if (!benchView.empty() && benchView != v.name) continue;
            for (AaMode m : modes) {
                if (quit) break;
                aa = m;
                reconfigure();
                FlyCamera cam;
                cam.pos = v.pos;
                cam.yaw = v.yaw;
                cam.pitch = v.pitch;
                double acc[4] = {0, 0, 0, 0};
                for (int f = 0; f < warm + measured && !quit; ++f) {
                    // Ctrl+C o cerrar la ventana: terminar (SDL convierte las dos cosas en SDL_QUIT).
                    SDL_Event ev;
                    while (SDL_PollEvent(&ev))
                        if (ev.type == SDL_QUIT || (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE)) quit = true;
                    // Animación fija a 60 Hz desde t = 10 s: misma escena en cada ejecución.
                    const float tt = 10.0f + float(f) / 60.0f;
                    FrameInput in;
                    in.camera = cam.toCamera(aspect);
                    in.prevCamera = in.camera;
                    in.scene = Scene::at(tt, true);
                    in.prevScene = Scene::at(tt - 1.0f / 60.0f, true);
                    in.viewDist = viewDistance();
                    if (m == AaMode::Dlss) {
                        int i = (f % 32) + 1;
                        in.jitterX = halton(i, 2) - 0.5f;
                        in.jitterY = halton(i, 3) - 0.5f;
                    }
                    in.footprint = float(renderer.width()) / float(outW);
                    in.night = v.night;
                    in.restir = restir;
                    in.gi = gi;
                    in.lanterns = v.lanterns;
                    in.scenario = v.scenario;
                    in.resetHistory = f == 0;
                    in.frameIndex = f;
                    uint32_t idx;
                    if (!vk.beginFrame(idx)) continue;
                    VkCommandBuffer cmd = vk.frame().cmd;
                    renderer.record(cmd, vk.slot(), in);
                    const Image* out = &renderer.color();
                    if (m == AaMode::Dlss) {
                        dlss.evaluate(cmd, renderer.color(), renderer.depth(), renderer.motion(), -in.jitterX,
                                      -in.jitterY, f == 0);
                        out = &dlss.output();
                    }
                    renderer.markPostProcessDone(cmd);
                    overlay.setContent("", {});
                    overlay.present(cmd, *out, vk.swapchainImage(idx), vk.swapchainExtent());
                    vk.endFrame(idx);
                    if (f >= warm + VkContext::kFramesInFlight) {
                        acc[0] += renderer.gpuTlasMs();
                        acc[1] += renderer.gpuRaysMs();
                        acc[2] += renderer.gpuPostMs();
                        acc[3] += renderer.cpuInstanceMs();
                    }
                }
                if (quit) break;
                const double n = measured - VkContext::kFramesInFlight;
                std::printf("%-11s %-7s %9.3f %9.3f %9.3f %9.3f %9.3f\n", v.name, m == AaMode::Dlss ? "DLSS-P" : "nativo",
                            acc[0] / n, acc[1] / n, acc[2] / n, (acc[0] + acc[1] + acc[2]) / n, acc[3] / n);
                sumRays[m == AaMode::Dlss ? 0 : 1] += acc[1] / n;
                // Imagen de referencia: nativo, último fotograma (t y número de fotograma fijos).
                if (m == AaMode::Native && !benchDir.empty() &&
                    !saveImagePpm(vk, renderer.color(), benchDir + "/" + v.name + ".ppm"))
                    std::fprintf(stderr, "Aviso: no se pudo guardar %s/%s.ppm\n", benchDir.c_str(), v.name);
            }
        }
        if (quit) std::printf("benchmark interrumpido\n");
        else std::printf("suma de rayos: DLSS-P %.3f ms, nativo %.3f ms\n", sumRays[0], sumRays[1]);
        overlay.destroy();
        taa.destroy();
        renderer.destroy();
        dlss.destroy();
        vk.destroy();
        return 0;
    }
    FlyCamera fly;
    // Empezar mirando la plataforma con algo de altura, desde dentro de la plaza (a 7.5 del
    // centro): el mundo infinito la deja libre, así que no puede haber una esfera encima de la
    // cámara. Fuera de ella, una esfera flotante podía quedar justo en la posición inicial.
    fly.pos = Vec3(11.5f, 4.0f, 3.4f);
    fly.yaw = 3.43f;
    fly.pitch = -0.22f;
    Camera prevCam = fly.toCamera(aspect);
    bool running = true, paused = false, sea = true, reset = true, night = true;
    bool helpOpen = false; // panel de atajos: plegado (sólo una etiqueta) o desplegado
    bool ao = true;
    bool normalMaps = true; // B: mapas de normales del coche
    float t = 0.0f;
    int frame = 0;
    auto last = std::chrono::steady_clock::now();
    double fpsAccum = 0;
    int fpsFrames = 0;

    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = false;
            if (e.type == SDL_MOUSEMOTION && (e.motion.state & SDL_BUTTON_LMASK))
                fly.look(float(e.motion.xrel), float(e.motion.yrel));
            if (e.type != SDL_KEYDOWN) continue;
            SDL_Keycode k = e.key.keysym.sym;
            if (k == SDLK_ESCAPE) running = false;
            else if (k == SDLK_p) paused = !paused;
            else if (k == SDLK_m) { sea = !sea; reset = true; }
            else if (k == SDLK_n) { night = !night; reset = true; }
            else if (k == SDLK_o) ao = !ao;
            else if (k == SDLK_b) normalMaps = !normalMaps;
            else if (k == SDLK_r) { restir = !restir; reset = true; }
            else if (k == SDLK_g) { gi = !gi; reset = true; }
            else if (k == SDLK_TAB) { scenario = (scenario + 1) % 2; reset = true; }
            else if (k == SDLK_f) { lanternsOn = !lanternsOn; reset = true; }
            else if (k == SDLK_l) {
                preset = DlssPreset((int(preset) + 1) % 3);
                dlss.setPreset(preset);
                if (aa == AaMode::Dlss) reconfigure();
                reset = true;
            }
            else if (k == SDLK_h) helpOpen = !helpOpen;
            else if (k == SDLK_t) {
                float r = gridTeapots();
                setGridTeapots(r < 0.25f ? 0.5f : r < 0.75f ? 1.0f : 0.0f);
                reset = true;
            } else if (k == SDLK_v) {
                float d = viewDistance();
                setViewDistance(d < 120.0f ? 160.0f : d < 240.0f ? 320.0f : 80.0f);
            }
            else if (k == SDLK_SPACE) { aa = AaMode((int(aa) + 1) % 4); reconfigure(); reset = true; }
            else if (k >= SDLK_1 && k <= SDLK_5) { mode = DlssMode(k - SDLK_1); reconfigure(); reset = true; }
            else if (k == SDLK_MINUS || k == SDLK_KP_MINUS || k == SDLK_PLUS || k == SDLK_EQUALS || k == SDLK_KP_PLUS) {
                bool smaller = (k == SDLK_MINUS || k == SDLK_KP_MINUS);
                outIndex = std::clamp(outIndex + (smaller ? 1 : -1), 0, 4);
                outH = uint32_t(outHeights[outIndex]);
                outW = (uint32_t(float(outH) * aspect) + 1) & ~1u;
                reconfigure();
                reset = true;
            }
        }
        auto now = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        float simDt = paused ? 0.0f : std::min(dt, 0.1f);
        t += simDt;
        fly.update(SDL_GetKeyboardState(nullptr), std::min(dt, 0.1f));

        FrameInput in;
        in.camera = fly.toCamera(aspect);
        in.prevCamera = prevCam;
        prevCam = in.camera;
        in.scene = Scene::at(t, sea);
        in.prevScene = Scene::at(t - simDt, sea);
        in.viewDist = viewDistance();
        if (aa == AaMode::Dlss || aa == AaMode::NativeTaa) {
            // DLSS y TAA necesitan que el rayo de cada píxel caiga en un sitio distinto en cada
            // fotograma (jitter Halton(2,3)); así, al acumular, se ve el píxel entero.
            int i = (frame % 32) + 1;
            in.jitterX = halton(i, 2) - 0.5f;
            in.jitterY = halton(i, 3) - 0.5f;
        }
        // Huella de filtrado de texturas: al tamaño del píxel de salida.
        in.footprint = float(renderer.width()) / float(outW);
        in.samplesPerPixel = aa == AaMode::NativeSsaa4 ? 4 : 1;
        in.night = night;
        in.ambientOcclusion = ao;
        in.normalMaps = normalMaps;
        in.restir = restir;
        in.gi = gi;
        in.lanterns = lanternsOn ? lanternCount : 0;
        in.scenario = scenario;
        in.resetHistory = reset;
        in.frameIndex = frame;
        ++frame;

        // Panel de atajos con el estado actual de cada opción (sólo se redibuja si cambia).
        {
            char res[32], tp[16], vd[16];
            std::snprintf(res, sizeof res, "%ux%u", outW, outH);
            std::snprintf(tp, sizeof tp, "%.0f %%", gridTeapots() * 100.0f);
            std::snprintf(vd, sizeof vd, "%.0f", viewDistance());
            if (!helpOpen)
                overlay.setContent("H · ver atajos", {});
            else
                overlay.setContent("Atajos  (H para plegar)",
                                   {{"W A S D", "moverse (Shift corre)", ""},
                                    {"Q / E", "bajar / subir", ""},
                                    {"Flechas, ratón", "mirar", ""},
                                    {"Espacio", "suavizado", aaName(aa)},
                                    {"1 … 5", "calidad DLSS", dlssModeName(mode)},
                                    {"L", "red de DLSS", dlssPresetName(preset)},
                                    {"− / +", "resolución", res},
                                    {"Tab", "escenario", scenario == 1 ? "valle" : "mar"},
                                    {"N", "día / noche", night ? "noche" : "día"},
                                    {"G", "iluminación global (rebote)", gi ? "sí" : "no"},
                                    {"O", "oclusión ambiental (sin G)", ao ? "sí" : "no"},
                                    {"B", "mapas de normales del coche", normalMaps ? "sí" : "no"},
                                    {"F", "farolillos en el mar", lanternsOn ? std::to_string(lanternCount) : "no"},
                                    {"R", "sombras de las luces", restir ? "ReSTIR (1 rayo)" : "exactas (1 por luz)"},
                                    {"M", "mar / tablero", sea ? "mar" : "tablero"},
                                    {"T", "teteras", tp},
                                    {"V", "visión", vd},
                                    {"P", "pausa", paused ? "sí" : ""},
                                    {"Esc", "salir", ""}});
        }

        uint32_t idx;
        if (!vk.beginFrame(idx)) continue;
        VkCommandBuffer cmd = vk.frame().cmd;
        renderer.record(cmd, vk.slot(), in);
        if (aa == AaMode::Dlss) {
            // DLSS espera el jitter con el signo contrario al desplazamiento del rayo.
            dlss.evaluate(cmd, renderer.color(), renderer.depth(), renderer.motion(), -in.jitterX, -in.jitterY, reset);
            renderer.markPostProcessDone(cmd);
            overlay.present(cmd, dlss.output(), vk.swapchainImage(idx), vk.swapchainExtent());
        } else if (aa == AaMode::NativeTaa) {
            const Image& out = taa.record(cmd, reset);
            renderer.markPostProcessDone(cmd);
            overlay.present(cmd, out, vk.swapchainImage(idx), vk.swapchainExtent());
        } else {
            renderer.markPostProcessDone(cmd);
            overlay.present(cmd, renderer.color(), vk.swapchainImage(idx), vk.swapchainExtent());
        }
        vk.endFrame(idx);
        reset = false;

        fpsAccum += dt;
        if (++fpsFrames == 30) {
            char title[320];
            std::snprintf(title, sizeof title,
                          "Raytracer GPU | %s | render %ux%u -> %ux%u | %zu instancias | %.1f fps | GPU: TLAS %.2f ms, "
                          "rayos %.2f ms, suavizado %.2f ms | CPU instancias %.2f ms",
                          aa == AaMode::Dlss ? dlssModeName(mode) : aaName(aa), renderer.width(), renderer.height(),
                          outW, outH,
                          renderer.lastInstanceCount(), fpsFrames / fpsAccum, renderer.gpuTlasMs(),
                          renderer.gpuRaysMs(), renderer.gpuPostMs(), renderer.cpuInstanceMs());
            SDL_SetWindowTitle(vk.window, title);
            std::printf("%s\n", title);
            fpsAccum = 0;
            fpsFrames = 0;
        }
    }
    overlay.destroy();
    taa.destroy();
    renderer.destroy();
    dlss.destroy();
    vk.destroy();
    return 0;
}
