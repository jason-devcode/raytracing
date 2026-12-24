// Renderizador de la versión GPU: un fotograma de rayos. Pide al escenario sus objetos y luces,
// construye el TLAS, rellena el uniform del fotograma y lanza el compute shader que traza
// (shaders/raytrace.comp).
//
// Salidas, a resolución de render (lo que necesita DLSS):
//   color (RGBA16F, luz lineal ya expuesta), profundidad (R32F) y motion vectors (RG16F).
#pragma once
#include "accel.h"
#include "atmosphere.h"
#include "city_moulds.h"
#include "compute_pipeline.h"
#include "frame_input.h"
#include "mesh_library.h"
#include "scenario.h"
#include "ocean_waves.h"
#include "sky_baker.h"

#include <memory>

class GpuRenderer {
public:
    bool init(VkContext& vk, uint32_t renderW, uint32_t renderH, std::string& error);
    // La tetera: todas las teteras de la escena son instancias de este mismo BLAS.
    void setMesh(const Mesh& mesh);
    // El modelo del centro de la plataforma (el coche), con sus materiales y texturas.
    // Sin él, en la plataforma se pone la tetera.
    bool setCenterModel(const Mesh& mesh, std::string& error);
    // Los escenarios con modelos grandes no caben juntos en la tarjeta: al entrar en uno se suelta el
    // anterior. fits: ¿cabe esta malla ahora mismo? (una estimación, algo por encima).
    void releaseScenes();
    bool fits(size_t triangles, std::string& error) const;
    // El edificio del pabellón (escenario 3); de paso crea sus vidrios, los árboles y los arbustos.
    bool setPavilion(const Mesh& mesh, std::string& error);
    // Una escena de interior: which = 0 el garaje (escenario 2), 1 el estudio (escenario 4). Sus luces
    // se activan aparte, al entrar en ella.
    bool setInterior(int which, const Mesh& mesh, const std::vector<Mesh>& moulds, std::string& error);
    void useInteriorLights(const SceneLights& lights);
    // Compila el shader de la ciudad, que es muy largo: la primera vez el controlador tarda (luego lo guarda). Se puede llamar
    // desde otro hilo.
    bool prepareCity(std::string& error);
    // Los moldes de la ciudad (escenario 5). Suelta cada malla en cuanto está en la tarjeta.
    bool setCity(CityCatalog catalog, CityMeshes& meshes, std::string& error);
    Vec3 currentSun() const { return shownSun; } // hacia dónde está el sol (o la luna) en el último fotograma
    MeshLibrary& meshes() { return meshLib; }
    void destroy();
    void resize(uint32_t renderW, uint32_t renderH);

    // Graba en cmd: hornear el cielo, construir el TLAS de este fotograma y trazar los rayos.
    void record(VkCommandBuffer cmd, int slot, const FrameInput& in);

    const Image& color() const { return colorImg; }
    const Image& depth() const { return depthImg; }
    const Image& motion() const { return motionImg; }
    uint32_t width() const { return renderW; }
    uint32_t height() const { return renderH; }
    size_t lastInstanceCount() const { return lastInstances; }

    // Cronómetros. Tras record() y lo que se grabe después (DLSS, copia a pantalla), llamar a
    // markPostProcessDone(). Los tiempos son los del último fotograma terminado de ese hueco.
    void markPostProcessDone(VkCommandBuffer cmd);
    float gpuTlasMs() const { return gpuMs[0]; }
    float gpuRaysMs() const { return gpuMs[1]; }
    float gpuPostMs() const { return gpuMs[2]; }
    float cpuInstanceMs() const { return cpuInstancesMs; } // escenario + instancias + luces

private:
    // Recursos por fotograma en vuelo: el TLAS y los buffers del fotograma N no se pueden
    // tocar mientras la GPU aún está trazando el N-1.
    struct Slot {
        Tlas tlas;
        Buffer objs, ubo, lights; // lights: las luces puntuales de este fotograma
        Buffer lightGrid;         // qué luces llegan a cada celda del suelo (light_grid.h; en la ciudad, city_lights.h)
        Buffer lamps;             // las farolas y faros de la ciudad
        Vec3 lampCorner;
        VkDescriptorSet set = VK_NULL_HANDLE;
        Image air;      // el cielo de la hora de este fotograma (atmosphere.h)
        Buffer airData;
        int airVersion = -1;
        bool timed = false; // ya tiene marcas de tiempo de un fotograma anterior
    };
    void createDescriptors();
    void createImages();
    void destroyImages();
    void writeImageDescriptors();
    void finishBatch();
    int addMesh(const Mesh& mesh, std::string& error); // y reescribe los descriptores de las mallas
    void createProceduralMeshes();                     // pasto y cristal del valle
    void readTimestamps(Slot& s, int slotIndex);
    void fillFrameUniform(VkCommandBuffer cmd, const FrameInput& in, Slot& s);

    VkContext* vk = nullptr;
    uint32_t renderW = 0, renderH = 0;
    Image colorImg, depthImg, motionImg;
    bool imagesFresh = true; // recién creadas: su layout es UNDEFINED

    SkyBaker sky;
    Atmosphere atmosphere;
    Atmosphere::State air;
    int airVersion = 0;
    float airHour = -1;
    void updateAir(VkCommandBuffer cmd, Slot& s, float hour, bool& jump);
    OceanWaves ocean;
    MeshLibrary meshLib;
    SceneAssets assets;
    std::unique_ptr<Scenario> scenarios[kScenarioCount];
    int teapotMesh = -1, centerMesh = -1, crystalMesh = -1, interiorMesh[2] = {-1, -1}, pavilionMesh = -1, windowsMesh = -1, grassMesh[3] = {-1, -1, -1};
    int baseMeshes = 0; // las que están siempre (tetera, coche, pasto, cristal)
    std::vector<int> mouldMesh;
    CityCatalog city;
    int cityRelief = 0; // el primero de los materiales con altura
    const SceneLights* room = nullptr;
    int treeMesh[3] = {-1, -1, -1}, bushMesh[3] = {-1, -1, -1}, tuftMesh = -1, rockMesh = -1;

    // Reservorios de ReSTIR y luz indirecta acumulada (48 bytes por píxel), uno por fotograma
    // alternando: el fotograma escribe en uno y lee del otro (el del fotograma anterior).
    Buffer reservoirs[2];
    int historyFrames = 0; // fotogramas seguidos con reservorios válidos

    AccelStruct sphereBlas; // una caja que envuelve a la esfera unidad (el shader resuelve la esfera)
    // Caja [-1, 1]^3 en triángulos (plataforma, postes): el hardware la resuelve solo, sin
    // pasar por el shader como haría con una caja procedural.
    AccelStruct boxBlas;
    Buffer boxVertices, boxIndices;

    Buffer emitterBuf; // las luces de área del interior (EmitterGPU); no cambian
    int emitterCount = 0;
    Vec3 shownSun{0, 1, 0};
    std::vector<EmitterGPU> roomEmitters; // las del escenario, sin los retoques del panel
    float roomLamps = 1.0f;
    int dayEmitters = 0;   // de ahí en adelante son lámparas, que sólo se encienden de noche
    bool lampsOn = false;
    int glassLamp = -1;    // el material del globo del techo del estudio
    void writeEmitters(float k);
    Vec3 roomSunDir{0, 1, 0}, roomSun{0, 0, 0}, roomAmbient{0, 0, 0};
    float roomSunRadius = 0.005f;

    std::vector<PointLight> lights;
    std::vector<VkAccelerationStructureInstanceKHR> instances;
    size_t lastInstances = 0;
    VkQueryPool queries = VK_NULL_HANDLE;
    float timestampPeriodNs = 1.0f;
    float gpuMs[3] = {0, 0, 0};
    float cpuInstancesMs = 0.0f;
    int currentSlot = 0;
    Slot slots[VkContext::kFramesInFlight];
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    ComputePipeline pipe, interiorPipe, cityPipe; // al aire libre, de interior y la ciudad
};
