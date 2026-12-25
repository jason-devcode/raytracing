// La aplicación: ventana, opciones (teclas y línea de órdenes), bucle de fotogramas, panel de
// atajos y benchmark. Lo que hace cada fotograma: FrameInput -> GpuRenderer -> suavizado (DLSS,
// TAA o nada) -> panel -> pantalla.
#pragma once
#include "bloom.h"
#include "camera_pass.h"
#include "dlss_gpu.h"
#include "fly_camera.h"
#include "overlay.h"
#include "renderer.h"
#include "scenario.h"
#include "scene_document.h"
#include "scene_layer.h"
#include "taa.h"
#include "ui.h"
#include "vk_context.h"

#include <functional>
#include <string>
#include <vector>

// Formas de obtener la imagen final, para comparar con la tecla Espacio.
enum class AaMode { Dlss, Native, NativeTaa, NativeSsaa4 };
const char* aaName(AaMode m);

// Todo lo que el usuario puede cambiar (con teclas o al arrancar).
struct Settings {
    bool vsync = true;
    bool bench = false;
    std::string benchDir, benchView; // --bench [carpeta] y --vista nombre
    std::string benchMode;           // --modo dlss | nativo (los dos, si no se dice)
    float pointX = -1, pointY = -1;  // --senalar x y (0..1): decir qué hay en ese punto de cada vista
    float benchSpeed = 0;            // --andar v: la cámara del benchmark avanza a v metros por segundo
    int benchFrames = 300;           // --fotogramas N: cuántos se miden
    ScenePaths paths;                // --centro, --interior, --pabellon, --estudio: otros modelos
    std::string firstScenario;       // --escenario mar|valle|garaje|pabellon|estudio|ciudad
    std::string sceneFile;           // --escena archivo.escena (edit/scene_file.h)
    bool restir = true;              // R: ReSTIR para las sombras de las luces puntuales (--sin-restir)
    bool gi = true;                  // G: iluminación global (--sin-gi: ambiente constante + AO)
    int lanternCount = 300;          // --farolillos N: cuántos farolillos pone la tecla F
    bool lanternsOn = false;         // F: farolillos flotando en el mar (muchas luces)
    bool sea = true;                 // M: mar / tablero
    bool night = true;               // N: día / noche
    bool ao = true;                  // O: oclusión ambiental (sin GI)
    bool normalMaps = true;          // B: mapas de normales del coche
    bool paused = false;             // P
    bool clockRuns = false;          // C: que corra el reloj
    float dayMinutes = 6.0f;         // lo que dura un día entero
    bool panelOpen = true;           // F1: el panel de controles
    Look look;                       // sus retoques
    bool helpOpen = false;           // H: panel de atajos desplegado
    AaMode aa = AaMode::Dlss;        // Espacio
    DlssMode dlssMode = DlssMode::Performance; // 1..5
    DlssPreset preset = DlssPreset::K;         // L
    int outIndex = 0;                // - / +: índice en kOutHeights

    bool parse(int argc, char** argv); // false si hay que salir
};

class App {
public:
    bool init(int argc, char** argv);
    int run(); // el bucle interactivo, o el benchmark con --bench
    void destroy();

private:
    static constexpr int kWinW = 1920, kWinH = 1080;
    static constexpr int kOutHeights[5] = {1080, 900, 720, 540, 360};

    void reconfigure();                   // tras cambiar el modo o la resolución de salida
    void handleKey(int key, bool& reset); // un SDL_Keycode
    // Pone el escenario n, con su cámara de partida si newView. Los que usan modelos se cargan la primera vez (son unos segundos); si no
    // está o falla, se queda en el primero.
    void enterScenario(int n, bool newView = true);
    bool loadScenario(Scenario& s);
    // Hace algo lento en otro hilo y, mientras, atiende a la ventana: si no, el escritorio cree que el programa se ha colgado.
    // draw: dibujar la barra; sólo si `work` no manda nada a la tarjeta (compilar sombreadores, leer archivos...).
    void background(const char* name, const char* step, bool draw, const std::function<void()>& work);
    void loadingFrame(const char* name, float progress, const char* step);
    Scenario& scenario() { return *scenarios[size_t(current)]; }
    // El sitio y la exposición de quien está en ese punto: dentro de una habitación o al aire libre.
    void adaptTo(const Vec3& eye, float follow, Look& look); // follow: cuánto se acerca en este fotograma (0..1)
    void runClock(float dt, float simDt);
    // La escena editable (edit/).
    void openScene(const std::string& path, bool& reset);
    void scenePanel();
    void buildPanel(bool& reset);         // el panel de controles (panel.cpp)
    void applyPending(bool& reset);       // lo que pide el panel, entre fotogramas
    void updateHud();                     // el panel de atajos (hud.cpp)
    // Graba y presenta un fotograma: rayos, suavizado y panel.
    bool renderFrame(const FrameInput& in, bool reset);
    int runBenchmark(); // benchmark.cpp

    Settings cfg;
    VkContext vk;
    DlssGpu dlss;
    GpuRenderer renderer;
    ScenarioList scenarios;
    int current = 0; // el que está puesto (Tab)
    SceneDocument document;
    SceneLayer layer{document};
    ObjectId selected = 0;
    float pickX = -1, pickY = -1; // lo que se ha señalado con el botón derecho
    std::string sceneMessage, pendingScene;
    TaaPass taa;
    BloomPass bloom;
    CameraPass lens;
    Overlay overlay;
    FlyCamera fly;
    UiLayer ui;
    Image blank;                   // fondo negro de la pantalla de carga al arrancar
    bool anyFrame = false, quitAfterLoading = false;
    int pendingScenario = -1, material = -1;
    bool pendingResize = false, pendingShot = false;
    char materialFilter[64] = "";
    std::string shotMessage;
    float frameMs[120] = {}, shownFps = 0;
    int frameMsAt = 0;
    static float outdoorExposure(const Look& look); // en diafragmas
    float adapted = 0.0f, outsideNow = 0.0f;        // cómo va la adaptación al salir del estudio
    std::vector<bool> clockIn; // cada escenario recuerda si va con el reloj
    float hourTarget = -1.0f; // hora a la que se está yendo deprisa (-1: a ninguna)
    bool isDark() const;
    int commonMeshes = 0; // las que están siempre: al cambiar de escenario, las demás se sueltan
    Mesh teapot;          // tiene que vivir mientras se usa (setSceneMesh)
    uint32_t outW = kWinW, outH = kWinH;
    float aspect = float(kWinW) / float(kWinH);
};
