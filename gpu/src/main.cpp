// Raytracer por GPU (versión 2): todo el render en la GPU con los RT cores, y DLSS sobre
// las imágenes que deja el shader, sin pasar nunca por la CPU.
//
// Teclas (las mismas que la versión CPU, salvo Espacio):
//   W A S D  moverse (Shift = correr)   Q / E  bajar / subir
//   flechas / ratón (arrastrar)  mirar
//   Espacio  DLSS / render nativo a resolución completa
//   1..5     modo DLSS: Ultra Perf, Perf, Balanced, Quality, DLAA
//   - / +    resolución de salida (1080p, 900p, 720p, 540p, 360p)
//   T        teteras en el mundo infinito: 0 % / 50 % / 100 %
//   V        distancia de visión: 80 / 160 / 320
//   M  mar / tablero   P  pausa   Esc  salir
#include "dlss_gpu.h"
#include "fly_camera.h"
#include "renderer.h"
#include "vk_context.h"

#include <chrono>
#include <cstdio>

int main(int argc, char** argv) {
    const int winW = 1920, winH = 1080;
    bool vsync = true;
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--no-vsync") vsync = false;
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
    bool useDlss = true;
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
    // Aplica un cambio de modo/resolución: DLSS decide la resolución de render.
    auto reconfigure = [&]() {
        if (useDlss) {
            if (!dlss.configure(outW, outH, mode, err)) std::fprintf(stderr, "%s\n", err.c_str());
            renderer.resize(dlss.renderWidth(), dlss.renderHeight());
        } else {
            renderer.resize(outW, outH); // nativo: un rayo por píxel de salida
        }
    };

    const float aspect = float(winW) / float(winH);
    FlyCamera fly;
    Camera prevCam = fly.toCamera(aspect);
    bool running = true, paused = false, sea = true, reset = true;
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
            else if (k == SDLK_t) {
                float r = gridTeapots();
                setGridTeapots(r < 0.25f ? 0.5f : r < 0.75f ? 1.0f : 0.0f);
                reset = true;
            } else if (k == SDLK_v) {
                float d = viewDistance();
                setViewDistance(d < 120.0f ? 160.0f : d < 240.0f ? 320.0f : 80.0f);
            }
            else if (k == SDLK_SPACE) { useDlss = !useDlss; reconfigure(); reset = true; }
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
        if (useDlss) {
            // Jitter Halton(2,3) y huella de filtrado al tamaño del píxel de salida (como la CPU).
            int i = (frame % 32) + 1;
            in.jitterX = halton(i, 2) - 0.5f;
            in.jitterY = halton(i, 3) - 0.5f;
            in.footprint = float(renderer.width()) / float(outW);
        }
        ++frame;

        uint32_t idx;
        if (!vk.beginFrame(idx)) continue;
        VkCommandBuffer cmd = vk.frame().cmd;
        renderer.record(cmd, vk.slot(), in);
        if (useDlss) {
            // DLSS espera el jitter con el signo contrario al desplazamiento del rayo.
            dlss.evaluate(cmd, renderer.color(), renderer.depth(), renderer.motion(), -in.jitterX, -in.jitterY, reset);
            renderer.markPostProcessDone(cmd);
            renderer.blitToSwapchain(cmd, vk.swapchainImage(idx), vk.swapchainExtent(), dlss.output());
        } else {
            renderer.markPostProcessDone(cmd);
            renderer.blitToSwapchain(cmd, vk.swapchainImage(idx), vk.swapchainExtent(), renderer.color());
        }
        vk.endFrame(idx);
        reset = false;

        fpsAccum += dt;
        if (++fpsFrames == 30) {
            char title[320];
            std::snprintf(title, sizeof title,
                          "Raytracer GPU | %s | render %ux%u -> %ux%u | %zu instancias | %.1f fps | GPU: TLAS %.2f ms, "
                          "rayos %.2f ms, DLSS %.2f ms | CPU instancias %.2f ms",
                          useDlss ? dlssModeName(mode) : "nativo", renderer.width(), renderer.height(), outW, outH,
                          renderer.lastInstanceCount(), fpsFrames / fpsAccum, renderer.gpuTlasMs(),
                          renderer.gpuRaysMs(), renderer.gpuPostMs(), renderer.cpuInstanceMs());
            SDL_SetWindowTitle(vk.window, title);
            std::printf("%s\n", title);
            fpsAccum = 0;
            fpsFrames = 0;
        }
    }
    renderer.destroy();
    dlss.destroy();
    vk.destroy();
    return 0;
}
