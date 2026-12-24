// Benchmark (--bench [carpeta] [--vista nombre], las que empiecen así): vistas fijas con la animación a 60 Hz desde
// t = 10 s, sin vsync. Para cada vista y modo (DLSS Performance y nativo) imprime los tiempos
// medios de la GPU (TLAS, rayos, post), la CPU de las instancias y el tiempo real por fotograma,
// y guarda la imagen nativa (para comprobar que una optimización no cambia el resultado).
#include "app.h"
#include "image_io.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>

int App::runBenchmark() {
    struct View {
        const char* name;
        Vec3 pos;
        float yaw, pitch;
        bool night;
        int lanterns;
        int scenario = 0;
        float fov = 50.0f;
        float hour = -1.0f; // con el reloj a esa hora (-1: la luz fija del escenario)
    };
    const View views[] = {{"plataforma", Vec3(11.5f, 4.0f, 3.4f), 3.43f, -0.22f, true, 0},
                          {"coche", Vec3(4.3f, 2.0f, 1.25f), 3.43f, -0.22f, true, 0},
                          {"mar_dia", Vec3(7.2f, 3.0f, 2.1f), 0.3f, -0.08f, false, 0},
                          // Muchas luces: los farolillos, vistos desde lo alto de la plataforma.
                          {"farolillos", Vec3(9.0f, 6.5f, 9.0f), 3.93f, -0.38f, true, cfg.lanternCount},
                          // La plataforma de día, con farolillos (para comparar la paleta de día).
                          {"dia", Vec3(9.0f, 3.2f, 9.0f), 3.93f, -0.18f, false, cfg.lanternCount},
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
                          {"cristales", Vec3(8.6f, 2.0f, 8.2f), 3.85f, -0.08f, false, 0, 1},
                          // Mirando a las nubes (y de noche).
                          {"cielo", Vec3(11.5f, 4.0f, 3.4f), 3.43f, 0.45f, false, 0, 1},
                          {"cielo_noche", Vec3(11.5f, 4.0f, 3.4f), 3.43f, 0.45f, true, 0, 1},
                          // El garaje: la cámara de Blender (con su zoom), el frontal de cerca y
                          // una vista general.
                          {"garaje", Vec3(-10.162f, 0.474f, 3.023f), -0.9134f, 0.0199f, true, 0, 2, 16.461f},
                          {"garaje_coche", Vec3(0.3f, 1.05f, -6.6f), -1.10f, -0.07f, true, 0, 2, 38.0f},
                          {"garaje_general", Vec3(-6.0f, 2.2f, 0.0f), -1.05f, -0.03f, true, 0, 2, 55.0f},
                          // El pabellón: desde la carretera (y de noche), la terraza y por dentro.
                          {"pabellon", Vec3(-11.2f, 4.3f, 37.0f), -1.10f, -0.05f, false, 0, 3},
                          {"pabellon_noche", Vec3(-11.2f, 4.3f, 37.0f), -1.10f, -0.05f, true, 0, 3},
                          {"pabellon_terraza", Vec3(-1.5f, 3.0f, 24.0f), -0.75f, -0.08f, false, 0, 3},
                          {"pabellon_dentro", Vec3(-2.6f, 3.1f, 13.6f), -0.55f, -0.05f, false, 0, 3},
                          // El estudio: la cámara de Blender.
                          {"estudio", Vec3(2.62f, 1.38f, 2.30f), 0, 0, false, 0, 4},
                          // El jardín: la casa, la terraza, desde la puerta y desde el aire.
                          {"jardin_casa", Vec3(-14.2f, 1.65f, 8.6f), -0.69f, 0.02f, false, 0, 4, 47.0f},
                          {"jardin_terraza", Vec3(-8.9f, 1.6f, -3.9f), 0.89f, -0.05f, false, 0, 4, 47.0f},
                          {"jardin_puerta", Vec3(-3.9f, 1.6f, 1.2f), 3.36f, -0.03f, false, 0, 4, 47.0f},
                          {"jardin_aire", Vec3(-24.0f, 13.0f, 14.0f), -0.61f, -0.46f, false, 0, 4, 38.0f},
                          // El día entero en el jardín, y la noche por dentro y en los demás escenarios.
                          {"dia_0600", Vec3(-3.9f, 1.6f, 1.2f), 3.02f, 0.10f, false, 0, 4, 55.0f, 7.0f},
                          {"dia_1300", Vec3(-3.9f, 1.6f, 1.2f), 3.02f, 0.10f, false, 0, 4, 55.0f, 13.0f},
                          {"dia_1800", Vec3(-3.9f, 1.6f, 1.2f), 3.02f, 0.10f, false, 0, 4, 55.0f, 18.4f},
                          {"dia_1920", Vec3(-3.9f, 1.6f, 1.2f), 3.02f, 0.10f, false, 0, 4, 55.0f, 19.3f},
                          {"dia_1950", Vec3(-3.9f, 1.6f, 1.2f), 3.02f, 0.10f, false, 0, 4, 55.0f, 19.85f},
                          {"dia_2230", Vec3(-14.2f, 1.65f, 8.6f), -0.69f, 0.10f, false, 0, 4, 55.0f, 22.5f},
                          {"dia_estrellas", Vec3(-12.0f, 1.65f, 6.0f), 0.60f, 0.62f, false, 0, 4, 65.0f, 1.5f},
                          {"cerca_sol", Vec3(-5.0f, 1.7f, 1.2f), 2.72f, 0.16f, false, 0, 4, 47.0f, 17.6f},
                          {"cerca_ocaso", Vec3(11.5f, 6.0f, 3.4f), 3.05f, 0.04f, false, 0, 0, 14.0f, 19.38f},
                          {"cerca_luna", Vec3(-10.0f, 1.7f, 1.2f), 1.47f, 0.76f, false, 0, 4, 8.0f, 22.5f},
                          {"cerca_estrellas", Vec3(11.5f, 4.0f, 3.4f), 3.2f, 0.55f, false, 0, 1, 70.0f, 3.5f},
                          {"hora_dentro", Vec3(2.62f, 1.38f, 2.30f), -2.30f, -0.106f, false, 0, 4, 47.5f, 22.0f},
                          {"hora_ocaso", Vec3(-14.2f, 1.65f, 8.6f), -0.69f, 0.05f, false, 0, 4, 50.0f, 19.2f},
                          {"hora_mar", Vec3(11.5f, 4.0f, 3.4f), 3.0f, -0.02f, false, 0, 0, 55.0f, 19.3f},
                          // La ciudad: el paseo marítimo, una avenida, un cruce, el callejón, la playa y desde el aire.
                          {"ciudad_paseo", Vec3(8.2f, 1.75f, 46.0f), -1.75f, 0.05f, false, 0, 5, 55.0f, 17.0f},
                          {"ciudad_calle", Vec3(-1.7f, 1.7f, 30.0f), -1.62f, 0.06f, false, 0, 5, 55.0f, 15.0f},
                          {"ciudad_cruce", Vec3(-74.0f, 1.8f, 8.6f), -2.5f, 0.05f, false, 0, 5, 60.0f, 16.0f},
                          {"ciudad_coche", Vec3(-0.6f, 1.45f, 38.0f), -2.05f, -0.12f, false, 0, 5, 45.0f, 13.0f},
                          {"ciudad_suelo", Vec3(-2.4f, 1.25f, 24.0f), -2.05f, -0.34f, false, 0, 5, 55.0f, 16.6f},
                          {"ciudad_acera", Vec3(-7.4f, 1.5f, 34.0f), -1.95f, -0.18f, false, 0, 5, 60.0f, 10.5f},
                          {"ciudad_callejon", Vec3(-45.0f, 1.7f, 70.0f), -1.62f, 0.10f, false, 0, 5, 62.0f, 13.5f},
                          {"ciudad_barrio", Vec3(-1250.0f, 6.0f, 60.0f), -2.4f, -0.05f, false, 0, 5, 58.0f, 16.0f},
                          {"casas_calle", Vec3(-413.2f, 1.6f, 200.0f), -1.60f, 0.0f, false, 0, 5, 55.0f, 14.5f},
                          {"casas_esquina", Vec3(-411.0f, 1.7f, 124.0f), 2.55f, 0.03f, false, 0, 5, 58.0f, 11.0f},
                          {"casas_aire", Vec3(-398.0f, 16.0f, 222.0f), -2.0f, -0.30f, false, 0, 5, 55.0f, 15.5f},
                          {"casas_coches", Vec3(-1.4f, 1.35f, 41.0f), -2.0f, -0.10f, false, 0, 5, 42.0f, 10.0f},
                          {"casas_contraluz", Vec3(16.0f, 1.6f, 74.0f), 0.0f, 0.06f, false, 0, 5, 60.0f, 7.9f},
                          {"casas_atardecer", Vec3(-411.0f, 1.7f, 150.0f), 3.1f, 0.05f, false, 0, 5, 60.0f, 18.4f},
                          {"casas_solar", Vec3(-245.0f, 1.6f, 80.0f), -1.62f, 0.02f, false, 0, 5, 58.0f, 14.0f},
                          {"casas_paseo", Vec3(23.2f, 1.7f, 70.0f), -1.72f, -0.05f, false, 0, 5, 55.0f, 9.2f},
                          {"ciudad_centro", Vec3(-560.0f, 1.8f, 800.0f), -1.57f, 0.18f, false, 0, 5, 65.0f, 16.0f},
                          {"ciudad_playa", Vec3(50.0f, 2.2f, 60.0f), -2.5f, 0.02f, false, 0, 5, 55.0f, 10.0f},
                          {"ciudad_aire", Vec3(190.0f, 75.0f, 220.0f), -2.35f, -0.16f, false, 0, 5, 50.0f, 16.5f},
                          {"ciudad_ocaso", Vec3(8.2f, 1.75f, 46.0f), -1.75f, 0.05f, false, 0, 5, 55.0f, 19.1f},
                          {"ciudad_noche", Vec3(-1.7f, 1.7f, 30.0f), -1.62f, 0.06f, false, 0, 5, 55.0f, 22.0f},
                          {"ciudad_noche_aire", Vec3(190.0f, 75.0f, 220.0f), -2.35f, -0.16f, false, 0, 5, 50.0f, 21.5f},
                          {"hora_valle", Vec3(11.5f, 4.0f, 3.4f), 3.2f, 0.02f, false, 0, 1, 55.0f, 18.7f}};
    const AaMode modes[] = {AaMode::Dlss, AaMode::Native};
    const int warm = 150, measured = cfg.benchFrames; // 150: que ya haya entrado el cielo definitivo
    if (!cfg.benchDir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(cfg.benchDir, ec);
        if (ec) std::fprintf(stderr, "Aviso: no se pudo crear %s (sin imágenes)\n", cfg.benchDir.c_str());
    }
    bool quit = false;
    std::printf("\n%-11s %-7s %9s %9s %9s %9s %9s %9s %7s\n", "vista", "modo", "TLAS", "rayos", "post", "GPU tot",
                "CPU inst", "fotogr.", "inst");
    double sumRays[2] = {0, 0};
    for (const View& v : views) {
        // --vista admite varias, separadas por comas (cada una, el principio del nombre).
        bool wanted = cfg.benchView.empty();
        for (size_t at = 0; at < cfg.benchView.size();) {
            const size_t end = std::min(cfg.benchView.find(',', at), cfg.benchView.size());
            wanted |= std::string(v.name).rfind(cfg.benchView.substr(at, end - at), 0) == 0;
            at = end + 1;
        }
        if (!wanted) continue;
        if ((v.scenario == 2 || v.scenario == 4) && !loadInterior(v.scenario == 4 ? 1 : 0)) continue;
        if (v.scenario == 3 && !loadPavilion()) continue;
        if (v.scenario == 5 && !loadCity()) continue;
        for (AaMode m : modes) {
            if (quit) break;
            if (!cfg.benchMode.empty() && (cfg.benchMode == "dlss") != (m == AaMode::Dlss)) continue;
            cfg.aa = m;
            reconfigure();
            FlyCamera cam;
            cam.pos = v.pos;
            cam.yaw = v.yaw;
            cam.pitch = v.pitch;
            cam.fov = v.fov;
            if (v.scenario == 4 && std::string(v.name) == "estudio" && interiorLights[1].hasCamera) {
                cam.pos = interiorLights[1].camPos;
                cam.lookToward(interiorLights[1].camDir);
                cam.fov = interiorLights[1].camFov;
            }
            double acc[4] = {0, 0, 0, 0};
            auto wall0 = std::chrono::steady_clock::now();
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
                in.restir = cfg.restir;
                in.gi = cfg.gi;
                in.lanterns = v.lanterns;
                in.scenario = v.scenario;
                if (v.hour >= 0 || v.scenario == 4) {
                    in.look.clock = true;
                    in.look.hour = v.hour >= 0 ? v.hour : 17.0f;
                    in.night = Atmosphere::sunAt(in.look.hour).y < -0.035f;
                }
                if (v.scenario == 5 || (v.scenario == 4 && !interiorLights[1].inside(cam.pos))) {
                    in.look.inRoom = 0;
                    in.look.exposure = outdoorExposure(in.look);
                }
                in.resetHistory = f == 0;
                in.frameIndex = f;
                overlay.setContent("", {});
                if (!renderFrame(in, f == 0)) continue;
                if (f == warm + VkContext::kFramesInFlight) wall0 = std::chrono::steady_clock::now();
                if (f >= warm + VkContext::kFramesInFlight) {
                    acc[0] += renderer.gpuTlasMs();
                    acc[1] += renderer.gpuRaysMs();
                    acc[2] += renderer.gpuPostMs();
                    acc[3] += renderer.cpuInstanceMs();
                }
            }
            if (quit) break;
            const double n = measured - VkContext::kFramesInFlight;
            // fotogr.: tiempo real entre fotogramas (sin vsync: el mayor de CPU y GPU).
            const double wallMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - wall0).count() / (n - 1);
            std::printf("%-11s %-7s %9.3f %9.3f %9.3f %9.3f %9.3f %9.3f %7zu\n", v.name, m == AaMode::Dlss ? "DLSS-P" : "nativo",
                        acc[0] / n, acc[1] / n, acc[2] / n, (acc[0] + acc[1] + acc[2]) / n, acc[3] / n, wallMs,
                        renderer.lastInstanceCount());
            sumRays[m == AaMode::Dlss ? 0 : 1] += acc[1] / n;
            // La imagen con DLSS, para ver lo que sale en pantalla (varía de una vez a otra).
            if (m == AaMode::Dlss && !cfg.benchDir.empty())
                saveImagePpm(vk, bloom.output(), cfg.benchDir + "/" + v.name + "_dlss.ppm");
            // Imagen de referencia: nativo, último fotograma (t y número de fotograma fijos).
            if (m == AaMode::Native && !cfg.benchDir.empty() &&
                !saveImagePpm(vk, bloom.output(), cfg.benchDir + "/" + v.name + ".ppm"))
                std::fprintf(stderr, "Aviso: no se pudo guardar %s/%s.ppm\n", cfg.benchDir.c_str(), v.name);
        }
    }
    if (quit) std::printf("benchmark interrumpido\n");
    else std::printf("suma de rayos: DLSS-P %.3f ms, nativo %.3f ms\n", sumRays[0], sumRays[1]);
    return 0;
}
