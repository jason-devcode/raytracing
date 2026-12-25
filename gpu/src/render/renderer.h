// Renderizador de la versión GPU: un fotograma de rayos. Pide al escenario (y a la escena editable) sus objetos y luces,
// construye el TLAS, rellena el uniform del fotograma y lanza el compute shader que traza
// (shaders/raytrace.comp).
//
// Salidas, a resolución de render (lo que necesita DLSS):
//   color (RGBA16F, luz lineal ya expuesta), profundidad (R32F) y motion vectors (RG16F).
#pragma once
#include "accel.h"
#include "atmosphere.h"
#include "city_lights.h"
#include "compute_pipeline.h"
#include "frame_input.h"
#include "ground_cache.h"
#include "mesh_library.h"
#include "instances.h"
#include "scenario.h"
#include "ocean_waves.h"
#include "sky_baker.h"

#include <optional>
#include <utility>

class GpuRenderer {
public:
    bool init(VkContext& vk, uint32_t renderW, uint32_t renderH, std::string& error);
    // Compila un programa de rayos, si no lo está. La primera vez el controlador tarda (luego lo guarda), así que se llama desde otro hilo
    // y antes de entrar en un escenario que lo use.
    bool prepare(RayProgram program, std::string& error);
    bool ready(RayProgram program) const { return programs[size_t(program)].pipeline; }
    Vec3 currentSun() const { return shownSun; } // hacia dónde está el sol (o la luna) en el último fotograma
    MeshLibrary& meshes() { return meshLib; }
    // La respuesta a FrameInput::pickX/Y, un par de fotogramas después.
    struct Picked {
        ObjectId object = 0;
        Vec3 point;
        float distance = -1; // negativa: el cielo, o el suelo que pone el shader
    };
    std::optional<Picked> takePick() { return std::exchange(picked, std::nullopt); }
    void destroy();
    void resize(uint32_t renderW, uint32_t renderH);

    // Graba en cmd: hornear el cielo, construir el TLAS de este fotograma y trazar los rayos.
    void record(VkCommandBuffer cmd, int slot, const FrameInput& in);

    const Image& color() const { return colorImg; }
    const Image& depth() const { return depthImg; }
    const Image& motion() const { return motionImg; }
    uint32_t width() const { return renderW; }
    uint32_t height() const { return renderH; }
    uint32_t staticObjectsFree() const { return store.staticFree(); }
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
        Buffer ubo, lights; // lights: las luces puntuales de este fotograma
        Buffer lightGrid;         // qué luces llegan a cada celda del suelo (light_grid.h; en la ciudad, city_lights.h)
        Buffer lamps;             // las luces de área (EmitterGPU): las de la habitación, o las farolas y faros de la ciudad
        Vec3 lampCorner;
        int emitters = 0;
        std::vector<ObjectId> owners; // qué es cada objeto móvil
        Buffer pick;                  // la respuesta de pick.comp
        bool picking = false;
        VkDescriptorSet set = VK_NULL_HANDLE;
        Image air;      // el cielo de la hora de este fotograma (atmosphere.h)
        Buffer airData;
        int airVersion = -1;
        uint32_t meshes = 0;          // con qué versión de la biblioteca se escribieron sus descriptores
        bool timed = false; // ya tiene marcas de tiempo de un fotograma anterior
    };
    void createImages();
    void destroyImages();
    void writeImageDescriptors();
    void readTimestamps(Slot& s, int slotIndex);
    void readPick(Slot& s);
    void writeLights(const FrameInput& in, Slot& s);
    // El uniform del fotograma (frame_uniform.cpp) y, de paso, el cielo.
    struct Light; // la hora, el sol y la noche de este fotograma
    void fillFrameUniform(VkCommandBuffer cmd, const FrameInput& in, Slot& s);
    void updateSky(VkCommandBuffer cmd, const FrameInput& in, Slot& s, const Light& light, bool jump, FrameUBO& u);
    void roomUniform(const FrameInput& in, const Slot& s, const Light& light, FrameUBO& u);
    void clockUniform(const FrameInput& in, const Light& light, FrameUBO& u);

    VkContext* vk = nullptr;
    uint32_t renderW = 0, renderH = 0;
    Image colorImg, depthImg, motionImg;

    SkyBaker sky;
    Atmosphere atmosphere;
    Atmosphere::State air;
    int airVersion = 0;
    float airHour = -1;
    void updateAir(VkCommandBuffer cmd, Slot& s, float hour, bool& jump);
    OceanWaves ocean;
    MeshLibrary meshLib;
    InstanceStore store;
    std::optional<Picked> picked;

    // Reservorios de ReSTIR y luz indirecta acumulada (48 bytes por píxel), uno por fotograma
    // alternando: el fotograma escribe en uno y lee del otro (el del fotograma anterior).
    Buffer reservoirs[2];
    int historyFrames = 0; // fotogramas seguidos con reservorios válidos

    Vec3 shownSun{0, 1, 0};
    bool lampsOn = false;           // las de noche
    int litGlass = -1;              // el material del globo que se ha encendido con ellas

    std::vector<PointLight> lights;
    CityLights cityLights;
    GroundCache ground; // sólo con RayProgram::Material
    size_t lastInstances = 0;
    VkQueryPool queries = VK_NULL_HANDLE;
    float timestampPeriodNs = 1.0f;
    float gpuMs[3] = {0, 0, 0};
    float cpuInstancesMs = 0.0f;
    int currentSlot = 0;
    Slot slots[VkContext::kFramesInFlight];
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    ComputePipeline programs[size_t(RayProgram::Count)], pickPipe;
};
