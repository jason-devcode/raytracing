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
#include "taa.h"
#include "ui.h"
#include "vk_context.h"

#include <functional>
#include <string>

// Formas de obtener la imagen final, para comparar con la tecla Espacio.
enum class AaMode { Dlss, Native, NativeTaa, NativeSsaa4 };
const char* aaName(AaMode m);

// Todo lo que el usuario puede cambiar (con teclas o al arrancar).
struct Settings {
    bool vsync = true;
    bool bench = false;
    std::string benchDir, benchView; // --bench [carpeta] y --vista nombre
    std::string benchMode;           // --modo dlss | nativo (los dos, si no se dice)
    int benchFrames = 300;           // --fotogramas N: cuántos se miden
    std::string centerModel;         // --centro otro.obj/.glb
    std::string pavilionModel;       // --pabellon modelo.glb: el edificio del escenario 3
    std::string studyScene;          // --estudio escena.glb: la del escenario 4
    std::string cityFolder;          // las piezas de la ciudad (gpu/tools/ciudad_descarga.py)
    std::string interiorScene;       // --interior escena.glb: la escena de Blender del escenario 2
    bool restir = true;              // R: ReSTIR para las sombras de las luces puntuales (--sin-restir)
    bool gi = true;                  // G: iluminación global (--sin-gi: ambiente constante + AO)
    int scenario = 0;                // Tab: 0 = el mar, 1 = el valle, 2 = el interior, 3 = el pabellón, 4 = el estudio (--escenario valle|garaje|pabellon|estudio)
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
    // Pone el escenario n con su cámara de partida. El interior se carga la primera vez (son
    // unos segundos); si no está o falla, se queda en el mar.
    void enterScenario(int n);
    bool loadInterior(int which); // 0 el garaje, 1 el estudio
    bool loadPavilion();
    bool loadCity();
    void releaseScenes();
    bool loadScene(const std::string& path, const char* name, std::string& err, const std::function<bool(const Mesh&, const std::vector<Mesh>&, std::string&)>& upload,
                   const std::vector<std::string>& moulds = {}); // sus moldes, si tiene
    void loadingFrame(const char* name, float progress, const char* step);
    bool scenarioAvailable(int n) const; // ¿está su modelo en el disco?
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
    bool clockIn[kScenarioCount] = {false, false, false, false, true, true};
    float hourTarget = -1.0f; // hora a la que se está yendo deprisa (-1: a ninguna)
    bool isDark() const;
    SceneLights interiorLights[2]; // las luces y la cámara del garaje y del estudio
    SceneLights cityLights;        // el sol sin reloj
    bool interiorLoaded[2] = {false, false}, pavilionLoaded = false, cityLoaded = false;
    Mesh teapot, centerMesh; // las mallas tienen que vivir mientras se usan (setSceneMesh)
    uint32_t outW = kWinW, outH = kWinH;
    float aspect = float(kWinW) / float(kWinH);
};
