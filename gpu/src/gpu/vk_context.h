// Contexto Vulkan de la versión GPU: instancia, dispositivo con ray tracing, cola,
// ventana con swapchain y utilidades para crear buffers e imágenes.
//
// A diferencia de la versión CPU (que sólo usaba Vulkan para DLSS), aquí todo ocurre en
// la GPU: el trazado de rayos, DLSS y la presentación en pantalla. La imagen nunca baja a
// la memoria de la CPU.
#pragma once
#include <vulkan/vulkan.h>
#include <SDL2/SDL.h>
#include <string>
#include <vector>

#define VK_CHECK(x)                                                                                   \
    do {                                                                                              \
        VkResult r_ = (x);                                                                            \
        if (r_ != VK_SUCCESS) {                                                                       \
            std::fprintf(stderr, "Vulkan: %s falló (%d) en %s:%d\n", #x, int(r_), __FILE__, __LINE__); \
            std::abort();                                                                             \
        }                                                                                             \
    } while (0)

struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
    VkDeviceAddress address = 0; // dirección en la GPU (para las estructuras de aceleración)
    void* mapped = nullptr;      // sólo si es visible desde la CPU
};

struct Image {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t width = 0, height = 0, depth = 1;
};

class VkContext {
public:
    // Crea todo: ventana SDL de width x height, Vulkan con las extensiones de ray tracing y
    // las que pida NGX (DLSS), y la swapchain.
    // vsync = false: presentar sin esperar al refresco (para medir el rendimiento real).
    // visible = false: la ventana existe pero no se enseña (para medir sin estorbar).
    bool init(const char* title, int width, int height, bool vsync, bool visible, std::string& error);
    void destroy();

    // --- recursos
    // Dónde vive un buffer. Shared: la CPU lo escribe en cada fotograma y la GPU lo lee muchas veces; va en la memoria de la
    // tarjeta si se puede escribir desde fuera (Resizable BAR). OJO: leerlo desde la CPU es lentísimo; sólo escribir, y seguido.
    enum class Memory { Device, Host, Shared };
    Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, Memory where);
    Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible) { return createBuffer(size, usage, hostVisible ? Memory::Host : Memory::Device); }
    void destroyBuffer(Buffer& b);
    Image createImage(uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage,
                      uint32_t depth = 1); // depth > 1: textura 3D
    void destroyImage(Image& img);
    // Copia datos de la CPU a un buffer en la GPU (a través de un buffer intermedio).
    void upload(Buffer& dst, const void* data, VkDeviceSize size);
    // Bytes de memoria de la tarjeta que quedan libres (contando lo que usan otros programas).
    VkDeviceSize freeVideoMemory() const;
    uint32_t findMemoryType(uint32_t bits, VkMemoryPropertyFlags props) const;
    bool hasMemoryType(uint32_t bits, VkMemoryPropertyFlags props) const;

    // Comandos de un solo uso (para inicializar cosas): begin -> grabar -> end (espera).
    VkCommandBuffer beginOneShot();
    void endOneShot(VkCommandBuffer cmd);

    static void imageBarrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
                             VkPipelineStageFlags srcStage, VkAccessFlags srcAccess, VkPipelineStageFlags dstStage,
                             VkAccessFlags dstAccess);

    // --- fotograma: adquirir imagen de la swapchain, grabar, presentar.
    static constexpr int kFramesInFlight = 2;
    struct Frame {
        VkCommandBuffer cmd;
        VkFence fence;
        VkSemaphore imageAvailable, renderFinished;
    };
    // Espera al fotograma anterior que usó este hueco y devuelve el comando listo para grabar.
    // Devuelve false si hay que recrear la swapchain (ventana redimensionada).
    bool beginFrame(uint32_t& swapIndex);
    void endFrame(uint32_t swapIndex);
    Frame& frame() { return frames[frameSlot]; }
    int slot() const { return frameSlot; } // hueco (0..kFramesInFlight-1) del fotograma actual
    VkImage swapchainImage(uint32_t i) const { return swapImages[i]; }
    VkExtent2D swapchainExtent() const { return swapExtent; }
    void recreateSwapchain();

    // --- funciones de extensión (ray tracing) cargadas en tiempo de ejecución
    PFN_vkCreateAccelerationStructureKHR vkCreateAccelerationStructureKHR = nullptr;
    PFN_vkDestroyAccelerationStructureKHR vkDestroyAccelerationStructureKHR = nullptr;
    PFN_vkGetAccelerationStructureBuildSizesKHR vkGetAccelerationStructureBuildSizesKHR = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR vkCmdBuildAccelerationStructuresKHR = nullptr;
    PFN_vkCmdWriteAccelerationStructuresPropertiesKHR vkCmdWriteAccelerationStructuresPropertiesKHR = nullptr;
    PFN_vkCmdCopyAccelerationStructureKHR vkCmdCopyAccelerationStructureKHR = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR vkGetAccelerationStructureDeviceAddressKHR = nullptr;

    SDL_Window* window = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queueFamily = 0;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkCommandPool cmdPool = VK_NULL_HANDLE;
    VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};

private:
    bool createSwapchain();
    void destroySwapchain();

    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    std::vector<VkImage> swapImages;
    VkExtent2D swapExtent{};
    VkFormat swapFormat = VK_FORMAT_B8G8R8A8_UNORM;
    Frame frames[kFramesInFlight]{};
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    int frameSlot = 0;
};
