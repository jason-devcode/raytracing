// Renderizador de la versión GPU: prepara la escena de cada fotograma (instancias en el
// TLAS + datos de los objetos) y lanza el compute shader que traza los rayos.
//
// Salidas, a resolución de render (lo que necesita DLSS):
//   color (RGBA16F, sRGB ya tonemapeado), profundidad (R32F) y motion vectors (RG16F).
#pragma once
#include "accel.h"
#include "raytracer.h" // Camera, Scene: el mismo mundo que la versión CPU
#include "tga.h"

struct FrameInput {
    Camera camera, prevCamera;
    Scene scene, prevScene;
    float jitterX = 0, jitterY = 0;
    float footprint = 1.0f; // huella del ray cone respecto al píxel de render
    float viewDist = 80.0f;
    int samplesPerPixel = 1; // 1, o 4 para el supermuestreo (SSAA x4)
    bool night = true;       // noche: luna, estrellas y poca luz ambiente
    bool platform = true;    // plataforma de mosaico con farolas en el centro (sustituye a la plaza)
    int scenario = 0;        // 0 = el mar con la plataforma de mosaico, 1 = el valle de pasto (Frutiger Aero)
    bool ambientOcclusion = true; // oclusión ambiental trazada (RTAO)
    bool normalMaps = true;       // mapas de normales de las mallas (el coche)
    bool restir = true;           // ReSTIR: un solo rayo de sombra por píxel para las luces puntuales
    bool resetHistory = false;    // la imagen anterior no vale (cambio de modo, de escena...)
    int lanterns = 0;
    bool gi = true;               // iluminación global (un rebote difuso) en vez de ambiente + AO             // farolillos flotando en el mar alrededor de la plataforma (muchas luces)
    int frameIndex = 0;      // para que los rayos de AO cambien de dirección en cada fotograma
};

// Luz puntual (farolas y farolillos): se ve como una bombilla y hace sombras.
struct PointLight {
    Vec3 pos;
    float bulbRadius;
    Vec3 color; // color x intensidad
    float range; // más allá no ilumina (y no se gasta su rayo de sombra)
    bool indoor = false; // lámpara de interior: encendida también de día
};

class GpuRenderer {
public:
    bool init(VkContext& vk, uint32_t renderW, uint32_t renderH, std::string& error);
    // Sube la malla (la tetera) y construye su BLAS. Todas las teteras de la escena son
    // instancias de este mismo BLAS. Se llama una sola vez.
    void setMesh(const Mesh& mesh);
    // El modelo del centro de la plataforma (el coche), con sus materiales y texturas.
    // Sin él, en la plataforma se pone la tetera.
    bool setCenterModel(const Mesh& mesh, std::string& error);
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
        Buffer objs, ubo, lights; // lights: las luces puntuales de este fotograma
        Buffer lightGrid;         // qué luces llegan a cada celda del suelo (ver renderer.cpp)
        VkDescriptorSet set = VK_NULL_HANDLE;
        bool timed = false; // ya tiene marcas de tiempo de un fotograma anterior
    };
    void createImages();
    void destroyImages();
    void writeImageDescriptors();

    // Cada malla tiene su BLAS; sus normales, UVs y materiales van todos juntos en unos
    // arrays globales, y cada instancia dice dónde empiezan sus triángulos (info.w).
    // Los triángulos de cristal van aparte, en su propio BLAS y en una instancia con otra
    // máscara: así los rayos de sombra y de oclusión ni los ven (la luz pasa) y todo lo demás
    // sigue siendo opaco para el hardware (sin preguntar al shader en cada impacto).
    struct MeshGPU {
        AccelStruct blas, glassBlas;
        Buffer vertices, indices, glassIndices;
        uint32_t firstTriangle = 0;      // primero los opacos...
        uint32_t firstGlassTriangle = 0; // ... y luego los de cristal
        Vec3 bmin, bmax;
    };
    int addMesh(const Mesh& mesh, std::string& error);
    void uploadMeshData();     // arrays globales + texturas -> GPU
    // Un array de texturas en la GPU: todas las capas del mismo tamaño, con sus mipmaps.
    struct TexArray {
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
    };
    // srgb: color (la GPU pasa a lineal al leer). Si no, datos (mapas de normales) tal cual.
    void uploadTextureArray(const std::vector<RgbaImage>& images, bool srgb, TexArray& out);
    void destroyTextureArray(TexArray& t);
    void writeMeshDescriptors();

    VkContext* vk = nullptr;
    uint32_t renderW = 0, renderH = 0;
    Image colorImg, depthImg, motionImg;
    // Cielo con nubes volumétricas, horneado en texturas (ver bakeSky): la anterior y la actual
    // (el raytracer funde las dos) y la que se está calculando, unas filas por fotograma.
    void initSky();
    void bakeSky(VkCommandBuffer cmd, const Vec3& sunDir, const Vec3& sunColor, bool night, float time);
    // 4096 de ancho: ~2 píxeles de pantalla por texel (con 1024 eran ~7.5 y se veía pixelado).
    static constexpr uint32_t kSkyW = 4096, kSkyH = 512, kSkyRowsPerFrame = 2;
    Image skyImg[3];
    int skyPrev = 0, skyCur = 1, skyBake = 2;
    uint32_t bakeRow = 0;
    float bakeTime = 0.0f, skyBlend = 1.0f;
    Vec3 bakedSun;
    int bakedNight = -1; // -1: todavía no hay nada horneado
    VkSampler skySampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout cloudSetLayout = VK_NULL_HANDLE;
    VkDescriptorPool cloudPool = VK_NULL_HANDLE;
    VkDescriptorSet cloudSets[3] = {};
    VkPipelineLayout cloudPipeLayout = VK_NULL_HANDLE;
    VkPipeline cloudPipe = VK_NULL_HANDLE;
    // Reservorios de ReSTIR y luz indirecta acumulada (48 bytes por píxel), uno por fotograma
    // alternando: el fotograma escribe en uno y lee del otro (el del fotograma anterior).
    Buffer reservoirs[2];
    int historyFrames = 0; // fotogramas seguidos con reservorios válidos
    bool imagesFresh = true; // recién creadas: su layout es UNDEFINED

    AccelStruct sphereBlas;
    // Caja [-1, 1]^3 en triángulos (plataforma, postes): el hardware la resuelve solo, sin
    // pasar por el shader como haría con una caja procedural.
    AccelStruct boxBlas;
    Buffer boxVertices, boxIndices;
    std::vector<MeshGPU> meshes;
    int teapotMesh = -1, centerMesh = -1;
    int grassMeshes[3] = {-1, -1, -1}; // 3 parches distintos de 1x1 m de briznas de pasto (el valle)
    int crystalMesh = -1;              // cristal de cuarzo: prisma hexagonal con punta (el valle)
    // Por esquina: normal (xyz, 0) y UV. Por triángulo: material y base del nivel de mip.
    // Por material: color difuso + capa de textura (-1 = sin textura), reflectividad, emisión,
    // mapa de normales y las transformaciones de UV de cada textura.
    std::vector<float> allNormals, allTangents, allUVs, allTriLod, allMaterials;
    std::vector<int32_t> allTriMat;
    std::vector<RgbaImage> textures, normalMaps;
    Buffer cornerNormalBuf, cornerUVBuf, triInfoBuf, materialBuf, cornerTangentBuf;
    TexArray colorTex, normalTex;
    VkSampler sampler = VK_NULL_HANDLE;
    std::vector<GridObject> gridNow;
    std::vector<PointLight> lights;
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
