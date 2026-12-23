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

private:
    struct Slot {
        Tlas tlas;
        Buffer objs, ubo;
        VkDescriptorSet set = VK_NULL_HANDLE;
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
    Slot slots[VkContext::kFramesInFlight];
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    size_t lastInstances = 0;
    std::vector<VkAccelerationStructureInstanceKHR> instances;
};
