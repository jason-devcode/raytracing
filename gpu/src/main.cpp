// Raytracer por GPU (versión 2): todo el render en la GPU con los RT cores.
//
// Teclas (las mismas que la versión CPU):
//   W A S D  moverse (Shift = correr)   Q / E  bajar / subir
//   flechas / ratón (arrastrar)  mirar  M  mar / tablero   P  pausa   Esc  salir
#include "fly_camera.h"
#include "renderer.h"
#include "vk_context.h"

#include <chrono>
#include <cstdio>

int main() {
    const int winW = 1280, winH = 720;
    VkContext vk;
    std::string err;
    if (!vk.init("Raytracer GPU", winW, winH, err)) {
        std::fprintf(stderr, "Error: %s\n", err.c_str());
        return 1;
    }
    GpuRenderer renderer;
    if (!renderer.init(vk, winW, winH, err)) {
        std::fprintf(stderr, "Error: %s\n", err.c_str());
        return 1;
    }

    const float aspect = float(winW) / float(winH);
    FlyCamera fly;
    Camera prevCam = fly.toCamera(aspect);
    bool running = true, paused = false, sea = true;
    float t = 0.0f;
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
            else if (k == SDLK_m) sea = !sea;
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

        uint32_t idx;
        if (!vk.beginFrame(idx)) continue;
        VkCommandBuffer cmd = vk.frame().cmd;
        renderer.record(cmd, vk.slot(), in);
        renderer.blitToSwapchain(cmd, vk.swapchainImage(idx), vk.swapchainExtent(), renderer.color());
        vk.endFrame(idx);

        fpsAccum += dt;
        if (++fpsFrames == 30) {
            char title[160];
            std::snprintf(title, sizeof title, "Raytracer GPU | %ux%u | %zu instancias | %.1f fps", renderer.width(),
                          renderer.height(), renderer.lastInstanceCount(), fpsFrames / fpsAccum);
            SDL_SetWindowTitle(vk.window, title);
            std::printf("%s\n", title);
            fpsAccum = 0;
            fpsFrames = 0;
        }
    }
    renderer.destroy();
    vk.destroy();
    return 0;
}
