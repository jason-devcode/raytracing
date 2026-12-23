// Raytracer por CPU + DLSS.
//
//   ./raytracer                 ventana interactiva (1920x1080, DLSS Performance)
//   ./raytracer --headless      sin ventana: guarda imágenes .ppm y mide el error frente a una referencia
//
// Teclas en la ventana:
//   Espacio  alternar DLSS / reescalado bilineal (para comparar)
//   1..5     modo de calidad: Ultra Perf, Perf, Balanced, Quality, DLAA
//   - / +    bajar/subir la resolución de salida de DLSS (1080p, 900p, 720p, 540p, 360p);
//            la CPU renderiza aún menos y SDL estira el resultado a la ventana
//   J        activar/desactivar el jitter (sin jitter, DLSS no puede reconstruir detalle)
//   P        pausar la animación
//   M        mar con olas / suelo de tablero
//   T        teteras en el mundo infinito: 0 % / 50 % / 100 % de las casillas ocupadas
//   V        distancia de visión: 80 / 160 / 320
//   K        paquetes de rayos SIMD on/off (16 rayos a la vez vs uno cada vez)
//   F        filtrado anisotrópico del tablero on/off (quita el muaré del fondo)
//   O        solapar CPU y GPU on/off (con on, la CPU traza el fotograma N+1 mientras la GPU hace DLSS del N)
//   W A S D  moverse (Shift = correr)      Q / E  bajar / subir
//   flechas  girar la cámara              ratón  arrastrar con el botón izquierdo para mirar
//   Esc      salir
#include "dlss_bridge.h"
#include "raytracer.h"

#include <SDL2/SDL.h>
#include <csignal>
#include <execinfo.h>
#include <unistd.h>
#include <omp.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

struct Options {
    int width = 1920, height = 1080;   // tamaño de la ventana
    int outWidth = 0, outHeight = 0;   // salida de DLSS (0 = igual que la ventana); SDL la estira a la ventana
    DlssQuality quality = DlssQuality::Performance;
    bool headless = false;
    int frames = 32;
    // DLSS espera el jitter con el signo contrario al desplazamiento del rayo:
    // medido con --headless, -1 da ~33 dB de PSNR frente a ~26 dB con +1.
    float jitterSign = -1.0f;
    bool animate = false; // en modo headless, por defecto escena quieta
    bool filter = true;   // filtrado anisotrópico del tablero
    bool packets = true;  // paquetes de rayos SIMD
    bool sea = true;      // mar con olas (false = suelo de tablero)
    std::string obj = RT_ASSETS_DIR "/teapot.obj"; // malla para el centro de la plaza ("" = ninguna)
    float teapots = 0.5f;  // proporción de casillas con tetera en el mundo infinito
    float viewDist = 80.0f;
};

// Reescalado bilineal clásico, para comparar con DLSS.
static void bilinearUpscale(const FrameBuffers& in, int ow, int oh, std::vector<uint8_t>& out) {
    out.resize(size_t(ow) * oh * 4);
    for (int y = 0; y < oh; ++y) {
        float sy = (y + 0.5f) * in.height / float(oh) - 0.5f;
        int y0 = std::clamp(int(std::floor(sy)), 0, in.height - 1), y1 = std::min(y0 + 1, in.height - 1);
        float fy = std::clamp(sy - y0, 0.0f, 1.0f);
        for (int x = 0; x < ow; ++x) {
            float sx = (x + 0.5f) * in.width / float(ow) - 0.5f;
            int x0 = std::clamp(int(std::floor(sx)), 0, in.width - 1), x1 = std::min(x0 + 1, in.width - 1);
            float fx = std::clamp(sx - x0, 0.0f, 1.0f);
            for (int c = 0; c < 4; ++c) {
                auto at = [&](int xx, int yy) { return in.color[(size_t(yy) * in.width + xx) * 4 + c]; };
                float v = (at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) +
                          (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy;
                out[(size_t(y) * ow + x) * 4 + c] = uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
            }
        }
    }
}

static void toRGBA8(const FrameBuffers& in, std::vector<uint8_t>& out) {
    out.resize(in.color.size());
    for (size_t i = 0; i < out.size(); ++i) out[i] = uint8_t(std::clamp(in.color[i], 0.0f, 1.0f) * 255.0f + 0.5f);
}

static void savePPM(const char* path, const std::vector<uint8_t>& rgba, int w, int h) {
    FILE* f = std::fopen(path, "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (size_t i = 0; i < size_t(w) * h; ++i) std::fwrite(&rgba[i * 4], 1, 3, f);
    std::fclose(f);
    std::printf("  guardado %s\n", path);
}

static double psnr(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, int w, int h) {
    double mse = 0;
    for (size_t i = 0; i < size_t(w) * h; ++i)
        for (int c = 0; c < 3; ++c) {
            double d = double(a[i * 4 + c]) - double(b[i * 4 + c]);
            mse += d * d;
        }
    mse /= double(w) * h * 3;
    return mse <= 0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
}

// Prepara los parámetros de un fotograma: escena y cámara en t y en t-dt, más el jitter.
// footprint: tamaño de la huella de filtrado respecto al píxel de render (0 = sin filtrar).
// Cámara libre: posición + dos ángulos (yaw = girar a los lados, pitch = mirar arriba/abajo).
struct FlyCamera {
    Vec3 pos{7.0f, 2.2f, 0.0f};
    float yaw = 3.14159265f; // mirando hacia -x, al centro de la plaza
    float pitch = -0.2f;

    Vec3 forward() const {
        return {std::cos(pitch) * std::cos(yaw), std::sin(pitch), std::cos(pitch) * std::sin(yaw)};
    }
    Camera toCamera(float aspect) const { return Camera::lookAt(pos, pos + forward(), 50.0f, aspect); }

    // Mueve la cámara según las teclas pulsadas ahora mismo. dt en segundos.
    void update(const Uint8* keys, float dt) {
        float speed = (keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]) ? 18.0f : 6.0f;
        // Avanzar y desplazarse lateralmente en horizontal, aunque se mire hacia arriba/abajo.
        Vec3 fwd(std::cos(yaw), 0.0f, std::sin(yaw));
        Vec3 right(-std::sin(yaw), 0.0f, std::cos(yaw));
        Vec3 move(0, 0, 0);
        if (keys[SDL_SCANCODE_W]) move += fwd;
        if (keys[SDL_SCANCODE_S]) move += -fwd;
        if (keys[SDL_SCANCODE_D]) move += right;
        if (keys[SDL_SCANCODE_A]) move += -right;
        if (keys[SDL_SCANCODE_E]) move += Vec3(0, 1, 0);
        if (keys[SDL_SCANCODE_Q]) move += Vec3(0, -1, 0);
        if (length(move) > 0) pos += normalize(move) * (speed * dt);
        pos.y = std::clamp(pos.y, 1.0f, 60.0f); // no meterse bajo las olas

        const float turn = 1.8f * dt; // radianes por segundo con las flechas
        if (keys[SDL_SCANCODE_LEFT]) yaw -= turn;
        if (keys[SDL_SCANCODE_RIGHT]) yaw += turn;
        if (keys[SDL_SCANCODE_UP]) pitch += turn;
        if (keys[SDL_SCANCODE_DOWN]) pitch -= turn;
        clampPitch();
    }
    void look(float dx, float dy) {
        yaw += dx * 0.0035f;
        pitch -= dy * 0.0035f;
        clampPitch();
    }
    void clampPitch() { pitch = std::clamp(pitch, -1.45f, 1.45f); }
};

// Parámetros de un fotograma: cámara actual y del fotograma anterior (para los motion
// vectors), escena en t y en t-dt, jitter y huella de filtrado.
static RenderParams makeParams(const Camera& cam, const Camera& prevCam, float t, float dt, int frameIndex,
                               bool useJitter, float footprint = 1.0f, bool packets = true, bool sea = true) {
    RenderParams p;
    p.usePackets = packets;
    p.filterTextures = footprint > 0.0f;
    p.footprintScale = footprint;
    p.camera = cam;
    p.prevCamera = prevCam;
    p.scene = Scene::at(t, sea);
    p.prevScene = Scene::at(t - dt, sea);
    if (useJitter) {
        // Halton(2,3) con un ciclo de 32 fotogramas, centrado en 0.
        int i = (frameIndex % 32) + 1;
        p.jitterX = halton(i, 2) - 0.5f;
        p.jitterY = halton(i, 3) - 0.5f;
    }
    return p;
}

// ---------------------------------------------------------------- modo sin ventana

static int runHeadless(const Options& opt, DlssUpscaler& dlss) {
    const int ow = dlss.outputWidth(), oh = dlss.outputHeight();
    const int rw = dlss.renderWidth(), rh = dlss.renderHeight();
    const float aspect = float(ow) / float(oh);
    const float t0 = 1.3f, dt = 1.0f / 30.0f;
    std::printf("Modo sin ventana: %d fotogramas, render %dx%d -> salida %dx%d (%s)\n", opt.frames, rw, rh, ow, oh,
                dlssQualityName(opt.quality));
    {
        long ns, nt;
        countGridObjects(orbitCamera(t0, aspect).pos, viewDistance(), ns, nt);
        std::printf("Dentro de la distancia de visión (%.0f): %ld teteras y %ld esferas\n", viewDistance(), nt, ns);
    }

    // Con DLSS, el tablero se filtra al tamaño del píxel de SALIDA (huella = render/salida).
    const float footprint = opt.filter ? float(rw) / float(ow) : 0.0f;
    FrameBuffers fb;
    fb.resize(rw, rh);
    std::vector<uint8_t> dlssOut, bilinear;
    std::string err;
    double cpuMs = 0, gpuMs = 0;
    for (int f = 0; f < opt.frames; ++f) {
        float t = opt.animate ? t0 + f * dt : t0;
        float frameDt = opt.animate ? dt : 0.0f;
        RenderParams p = makeParams(orbitCamera(t, aspect), orbitCamera(t - frameDt, aspect), t, frameDt, f, true,
                                    footprint, opt.packets, opt.sea);
        auto a = std::chrono::steady_clock::now();
        renderFrame(p, fb);
        auto b = std::chrono::steady_clock::now();
        if (!dlss.upscale(fb, p.jitterX * opt.jitterSign, p.jitterY * opt.jitterSign, f == 0, dlssOut, err)) {
            std::fprintf(stderr, "Error: %s\n", err.c_str());
            return 1;
        }
        auto c = std::chrono::steady_clock::now();
        if (f == 0) { // el primer fotograma incluye cargar la red neuronal de DLSS
            std::printf("Primer fotograma (incluye arranque de DLSS): %.0f ms\n",
                        std::chrono::duration<double, std::milli>(c - a).count());
            continue;
        }
        cpuMs += std::chrono::duration<double, std::milli>(b - a).count();
        gpuMs += std::chrono::duration<double, std::milli>(c - b).count();
    }
    int measured = std::max(1, opt.frames - 1);
    std::printf("Media por fotograma: raytracer CPU %.1f ms, subida+DLSS+descarga %.1f ms\n", cpuMs / measured,
                gpuMs / measured);
    std::printf("  -> sin solapar: %.1f ms por fotograma (%.0f fps)\n", (cpuMs + gpuMs) / measured,
                1000.0 * measured / (cpuMs + gpuMs));

    // Mismo bucle, pero solapando: la CPU traza el fotograma f mientras la GPU hace DLSS del f-1.
    {
        FrameBuffers fb2;
        fb2.resize(rw, rh);
        std::vector<uint8_t> tmp;
        auto a = std::chrono::steady_clock::now();
        for (int f = 0; f < opt.frames; ++f) {
            float t = opt.animate ? t0 + f * dt : t0;
            float fdt = opt.animate ? dt : 0.0f;
            RenderParams p =
                makeParams(orbitCamera(t, aspect), orbitCamera(t - fdt, aspect), t, fdt, f, true, footprint, opt.packets,
                           opt.sea);
            renderFrame(p, fb2);
            if (dlss.inFlight()) dlss.finish(tmp, err);
            dlss.submit(fb2, p.jitterX * opt.jitterSign, p.jitterY * opt.jitterSign, false, err);
        }
        dlss.finish(tmp, err);
        double total = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count();
        std::printf("  -> solapando:   %.1f ms por fotograma (%.0f fps)\n", total / opt.frames,
                    1000.0 * opt.frames / total);
    }
    bilinearUpscale(fb, ow, oh, bilinear);

    // Referencia: el mismo último fotograma renderizado directamente a resolución completa
    // con 16 muestras por píxel. Es "la verdad" contra la que comparamos.
    float tLast = opt.animate ? t0 + (opt.frames - 1) * dt : t0;
    Camera refCam = orbitCamera(tLast, aspect);
    RenderParams ref = makeParams(refCam, refCam, tLast, 0.0f, 0, false, opt.filter ? 1.0f : 0.0f, true, opt.sea);
    ref.samplesPerPixel = 16;
    FrameBuffers refFb;
    refFb.resize(ow, oh);
    std::printf("Renderizando referencia %dx%d a 16 muestras/píxel...\n", ow, oh);
    renderFrame(ref, refFb);
    std::vector<uint8_t> refOut;
    toRGBA8(refFb, refOut);

    std::printf("PSNR frente a la referencia (más alto = mejor):\n");
    std::printf("  bilineal: %.2f dB\n", psnr(bilinear, refOut, ow, oh));
    std::printf("  DLSS:     %.2f dB\n", psnr(dlssOut, refOut, ow, oh));
    savePPM("out_dlss.ppm", dlssOut, ow, oh);
    savePPM("out_bilinear.ppm", bilinear, ow, oh);
    savePPM("out_reference.ppm", refOut, ow, oh);
    return 0;
}

// ---------------------------------------------------------------- modo ventana

static int runWindow(Options opt, DlssUpscaler& dlss) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window* win = SDL_CreateWindow("CPU raytracer + DLSS", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       opt.width, opt.height, SDL_WINDOW_RESIZABLE);
    SDL_Renderer* ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    SDL_RenderSetLogicalSize(ren, opt.width, opt.height);
    // La salida de DLSS puede ser menor que la ventana: SDL la estira en la GPU con filtrado lineal.
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    int outW = dlss.outputWidth(), outH = dlss.outputHeight();
    SDL_Texture* tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, outW, outH);

    const float aspect = float(opt.width) / float(opt.height);
    FrameBuffers fb;
    fb.resize(dlss.renderWidth(), dlss.renderHeight());
    std::vector<uint8_t> pixels;
    std::string err;

    // Alturas de salida de DLSS que se recorren con +/- (el ancho sigue la proporción de la ventana).
    const int outHeights[] = {1080, 900, 720, 540, 360};
    int outIndex = 0;
    while (outIndex < 4 && outHeights[outIndex] > outH) ++outIndex;

    // Reconfigura DLSS (salida y calidad) y todo lo que depende de ello.
    auto reconfigure = [&](int w, int h, DlssQuality q) {
        if (!dlss.configure(w, h, q, err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            dlss.configure(outW, outH, opt.quality, err); // volvemos a lo que había
            return;
        }
        opt.quality = q;
        if (w != outW || h != outH) {
            outW = w;
            outH = h;
            SDL_DestroyTexture(tex);
            tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, outW, outH);
        }
        fb.resize(dlss.renderWidth(), dlss.renderHeight());
        pixels.clear();
    };

    bool running = true, useDlss = true, useJitter = true, paused = false, reset = true, overlap = true;
    float t = 0.0f;
    FlyCamera fly;
    Camera prevCam = fly.toCamera(aspect);
    int frame = 0;
    auto last = std::chrono::steady_clock::now();
    double fpsAccum = 0, rayMs = 0, upMs = 0, presentMs = 0;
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
            else if (k == SDLK_SPACE) { useDlss = !useDlss; reset = true; }
            else if (k == SDLK_j) useJitter = !useJitter;
            else if (k == SDLK_p) paused = !paused;
            else if (k == SDLK_o) overlap = !overlap;
            else if (k == SDLK_f) opt.filter = !opt.filter;
            else if (k == SDLK_k) opt.packets = !opt.packets;
            else if (k == SDLK_m) { opt.sea = !opt.sea; reset = true; }
            else if (k == SDLK_t) { // 0 % -> 50 % -> 100 % -> 0 %
                float r = gridTeapots();
                setGridTeapots(r < 0.25f ? 0.5f : r < 0.75f ? 1.0f : 0.0f);
                reset = true;
            } else if (k == SDLK_v) { // 80 -> 160 -> 320 -> 80
                float d = viewDistance();
                setViewDistance(d < 120.0f ? 160.0f : d < 240.0f ? 320.0f : 80.0f);
            }
            else if (k >= SDLK_1 && k <= SDLK_5) {
                reconfigure(outW, outH, DlssQuality(k - SDLK_1));
                reset = true;
            } else if (k == SDLK_MINUS || k == SDLK_KP_MINUS || k == SDLK_PLUS || k == SDLK_EQUALS ||
                       k == SDLK_KP_PLUS) {
                bool smaller = (k == SDLK_MINUS || k == SDLK_KP_MINUS);
                int next = std::clamp(outIndex + (smaller ? 1 : -1), 0, 4);
                if (next != outIndex) {
                    outIndex = next;
                    int h = outHeights[outIndex];
                    int w = (int(h * aspect) + 1) & ~1; // ancho par
                    reconfigure(w, h, opt.quality);
                    reset = true;
                }
            }
        }

        auto now = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        float simDt = paused ? 0.0f : std::min(dt, 0.1f);
        t += simDt;
        fly.update(SDL_GetKeyboardState(nullptr), std::min(dt, 0.1f)); // la cámara se mueve aunque esté en pausa
        Camera cam = fly.toCamera(aspect);

        // Huella de filtrado: con DLSS, el píxel de salida; sin DLSS, el de render.
        float footprint = !opt.filter ? 0.0f : useDlss ? float(fb.width) / float(outW) : 1.0f;
        RenderParams p =
            makeParams(cam, prevCam, t, simDt, frame++, useJitter && useDlss, footprint, opt.packets, opt.sea);
        prevCam = cam;
        auto tA = std::chrono::steady_clock::now();
        // Con solapamiento, mientras esto se ejecuta en la CPU la GPU sigue con el DLSS
        // del fotograma anterior.
        renderFrame(p, fb);
        auto tB = std::chrono::steady_clock::now();
        bool havePixels = true;
        const float jx = p.jitterX * opt.jitterSign, jy = p.jitterY * opt.jitterSign;
        if (useDlss && overlap) {
            // 1) recoger el fotograma anterior (normalmente la GPU ya terminó: espera ~0)
            havePixels = dlss.inFlight() && dlss.finish(pixels, err);
            // 2) enviar el actual; se mostrará en la siguiente vuelta (1 fotograma de latencia)
            if (!dlss.submit(fb, jx, jy, reset, err)) {
                std::fprintf(stderr, "Error: %s\n", err.c_str());
                break;
            }
        } else if (useDlss) {
            if (dlss.inFlight()) dlss.finish(pixels, err);
            if (!dlss.upscale(fb, jx, jy, reset, pixels, err)) {
                std::fprintf(stderr, "Error: %s\n", err.c_str());
                break;
            }
        } else {
            if (dlss.inFlight()) dlss.finish(pixels, err);
            bilinearUpscale(fb, outW, outH, pixels);
        }
        reset = false;
        auto tC = std::chrono::steady_clock::now();

        if (havePixels && pixels.size() == size_t(outW) * outH * 4) {
            SDL_UpdateTexture(tex, nullptr, pixels.data(), outW * 4);
            SDL_RenderClear(ren);
            SDL_RenderCopy(ren, tex, nullptr, nullptr);
            SDL_RenderPresent(ren);
        }
        auto tD = std::chrono::steady_clock::now();
        auto ms = [](auto x, auto y) { return std::chrono::duration<double, std::milli>(y - x).count(); };
        rayMs += ms(tA, tB);
        upMs += ms(tB, tC);
        presentMs += ms(tC, tD);

        fpsAccum += dt;
        if (++fpsFrames == 15) {
            char title[256];
            std::snprintf(title, sizeof title, "%s | %s | render %dx%d -> %dx%d | jitter %s | solapar %s | filtro %s | paquetes %s | %.1f fps",
                          useDlss ? "DLSS" : "Bilineal", dlssQualityName(opt.quality), fb.width, fb.height,
                          outW, outH, useJitter ? "on" : "off", overlap ? "on" : "off",
                          opt.filter ? "on" : "off", opt.packets ? "on" : "off", fpsFrames / fpsAccum);
            SDL_SetWindowTitle(win, title);
            long nSpheres, nTeapots;
            countGridObjects(fly.pos, viewDistance(), nSpheres, nTeapots);
            std::printf("[visión %.0f: %ld teteras + %ld esferas] ", viewDistance(), nTeapots, nSpheres);
            std::printf("%dx%d->%dx%d | %.1f fps | raytracer %.1f ms | %s %.1f ms%s | mostrar %.1f ms\n", fb.width, fb.height, outW, outH,
                        fpsFrames / fpsAccum, rayMs / fpsFrames, useDlss ? "DLSS" : "bilineal", upMs / fpsFrames,
                        useDlss && overlap ? " (espera+envío, la GPU va en paralelo)" : "", presentMs / fpsFrames);
            std::fflush(stdout);
            rayMs = upMs = presentMs = 0;
            fpsAccum = 0;
            fpsFrames = 0;
        }
    }
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}

// Si el programa revienta (segfault), imprime la pila de llamadas antes de morir.
// Las direcciones se traducen a archivo:línea con addr2line -e raytracer <dirección>.
static void crashHandler(int sig) {
    void* frames[64];
    int n = backtrace(frames, 64);
    const char msg[] = "\n*** El programa ha fallado. Pila de llamadas:\n";
    (void)!write(2, msg, sizeof msg - 1);
    backtrace_symbols_fd(frames, n, 2);
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

int main(int argc, char** argv) {
    // Pila propia para el manejador: si el fallo es por quedarse sin pila (stack overflow),
    // el manejador no podría ejecutarse en la pila agotada.
    static char altStack[1 << 16];
    stack_t ss{};
    ss.ss_sp = altStack;
    ss.ss_size = sizeof altStack;
    sigaltstack(&ss, nullptr);
    struct sigaction sa{};
    sa.sa_handler = crashHandler;
    sa.sa_flags = SA_ONSTACK;
    for (int sig : {SIGSEGV, SIGFPE, SIGBUS, SIGABRT, SIGILL}) sigaction(sig, &sa, nullptr);
    Options opt;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&] { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--headless") opt.headless = true;
        else if (a == "--animate") opt.animate = true;
        else if (a == "--no-filter") opt.filter = false;
        else if (a == "--no-packets") opt.packets = false;
        else if (a == "--no-sea") opt.sea = false;
        else if (a == "--obj") opt.obj = next();
        else if (a == "--no-obj") opt.obj.clear();
        else if (a == "--teapots") opt.teapots = float(std::atof(next()));
        else if (a == "--view-dist") opt.viewDist = float(std::atof(next()));
        else if (a == "--frames") opt.frames = std::atoi(next());
        else if (a == "--width") opt.width = std::atoi(next());
        else if (a == "--height") opt.height = std::atoi(next());
        else if (a == "--output") std::sscanf(next(), "%dx%d", &opt.outWidth, &opt.outHeight);
        else if (a == "--jitter-sign") opt.jitterSign = float(std::atof(next()));
        else if (a == "--quality") opt.quality = DlssQuality(std::clamp(std::atoi(next()) - 1, 0, 4));
        else {
            std::printf("Uso: %s [--headless] [--animate] [--frames N] [--width W] [--height H]\n"
                        "          [--output WxH] [--quality 1-5] [--jitter-sign 1|-1] [--no-filter] [--no-packets] [--no-sea]\n"
                        "          [--obj archivo.obj | --no-obj] [--teapots 0..1] [--view-dist D]\n",
                        argv[0]);
            return 0;
        }
    }

    std::string err;
    // Malla .obj para el centro de la plaza (por defecto, la tetera de Utah).
    Mesh mesh;
    if (!opt.obj.empty()) {
        auto t0 = std::chrono::steady_clock::now();
        if (mesh.load(opt.obj, err)) {
            setSceneMesh(&mesh);
            setGridTeapots(opt.teapots);
            std::printf("Malla %s: %zu triángulos, BVH de %zu nodos (%.0f ms)\n", opt.obj.c_str(), mesh.triangleCount(),
                        mesh.nodeCount(),
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        } else {
            std::fprintf(stderr, "Aviso: %s (sigo sin malla)\n", err.c_str());
        }
    }

    setViewDistance(opt.viewDist);
    DlssUpscaler dlss;
    if (opt.outWidth <= 0 || opt.outHeight <= 0) {
        opt.outWidth = opt.width;
        opt.outHeight = opt.height;
    }
    if (!dlss.init(err) || !dlss.configure(opt.outWidth, opt.outHeight, opt.quality, err)) {
        std::fprintf(stderr, "Error: %s\n", err.c_str());
        return 1;
    }
    std::printf("Raytracer: SIMD de %d carriles, %d hilos OpenMP\n", simdWidth(), omp_get_max_threads());
    std::printf("DLSS listo: %s, render %dx%d -> salida %dx%d\n", dlssQualityName(opt.quality), dlss.renderWidth(),
                dlss.renderHeight(), opt.outWidth, opt.outHeight);
    return opt.headless ? runHeadless(opt, dlss) : runWindow(opt, dlss);
}
