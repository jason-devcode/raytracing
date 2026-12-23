// Renderizador de la versión GPU: prepara la escena de cada fotograma (instancias en el
// TLAS + datos de los objetos) y lanza el compute shader que traza los rayos.
//
// Salidas, a resolución de render (lo que necesita DLSS):
//   color (RGBA16F, sRGB ya tonemapeado), profundidad (R32F) y motion vectors (RG16F).
#pragma once
#include "accel.h"
#include "raytracer.h" // Camera, Scene: el mismo mundo que la versión CPU

struct FrameInput {
    Camera camera, prevCamera;
    Scene scene, prevScene;
    float jitterX = 0, jitterY = 0;
    float footprint = 1.0f; // huella del ray cone respecto al píxel de render
    float viewDist = 80.0f;
    int samplesPerPixel = 1; // 1, o 4 para el supermuestreo (SSAA x4)
    bool night = true;       // noche: luna, estrellas y poca luz ambiente
    bool platform = true;    // plataforma de mosaico con farolas en el centro (sustituye a la plaza)
    bool ambientOcclusion = true; // oclusión ambiental trazada (RTAO)
    int frameIndex = 0;      // para que los rayos de AO cambien de dirección en cada fotograma
};

// Luz puntual (farolas y farolillos): se ve como una bombilla y hace sombras.
struct PointLight {
    Vec3 pos;
    float bulbRadius;
    Vec3 color; // color x intensidad
    float range; // más allá no ilumina (y no se gasta su rayo de sombra)
};

class GpuRenderer {
public:
    bool init(VkContext& vk, uint32_t renderW, uint32_t renderH, std::string& error);
    // Sube la malla (la tetera) y construye su BLAS. Todas las teteras de la escena son
    // instancias de este mismo BLAS.
    void setMesh(const Mesh& mesh);
    void destroy();
    void resize(uint32_t renderW, uint32_t renderH);

    // Graba en cmd: construir el TLAS de este fotograma y trazar los rayos.
    void record(VkCommandBuffer cmd, int slot, const FrameInput& in);
    // Copia (estirando) la imagen de color a la de la swapchain y la deja lista para presentar.
    void blitToSwapchain(VkCommandBuffer cmd, VkImage swapImage, VkExtent2D extent, const Image& src);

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
    float cpuInstanceMs() const { return cpuInstancesMs; }

private:
    struct Slot {
        Tlas tlas;
        Buffer objs, ubo;
        VkDescriptorSet set = VK_NULL_HANDLE;
        bool timed = false; // ya tiene marcas de tiempo de un fotograma anterior
    };
    void createImages();
    void destroyImages();
    void writeImageDescriptors();
    void writeMeshDescriptors();

    VkContext* vk = nullptr;
    uint32_t renderW = 0, renderH = 0;
    Image colorImg, depthImg, motionImg;
    bool imagesFresh = true; // recién creadas: su layout es UNDEFINED

    AccelStruct sphereBlas, meshBlas;
    Buffer meshVertices, meshNormals, meshIndices;
    std::vector<GridObject> gridNow;
    std::vector<PointLight> lights;
    Vec3 meshMin, meshMax;
    VkQueryPool queries = VK_NULL_HANDLE;
    float timestampPeriodNs = 1.0f;
    float gpuMs[3] = {0, 0, 0};
    float cpuInstancesMs = 0.0f;
    int currentSlot = 0;
    Slot slots[VkContext::kFramesInFlight];
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    size_t lastInstances = 0;
    std::vector<VkAccelerationStructureInstanceKHR> instances;
};
