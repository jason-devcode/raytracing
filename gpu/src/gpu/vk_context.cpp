#include "vk_context.h"

#include <SDL2/SDL_vulkan.h>
#include "nvsdk_ngx_vk.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static void addUnique(std::vector<const char*>& list, const char* name) {
    for (const char* n : list)
        if (std::strcmp(n, name) == 0) return;
    list.push_back(name);
}

bool VkContext::init(const char* title, int width, int height, bool vsync, bool visible, std::string& error) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        error = std::string("SDL_Init: ") + SDL_GetError();
        return false;
    }
    window = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, width, height,
                              SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | (visible ? 0u : uint32_t(SDL_WINDOW_HIDDEN)));
    if (!window) {
        error = std::string("SDL_CreateWindow: ") + SDL_GetError();
        return false;
    }

    // 1) Instancia: lo que pide SDL para la ventana + lo que pide NGX (DLSS).
    unsigned ngxInstCount = 0, ngxDevCount = 0;
    const char** ngxInst = nullptr;
    const char** ngxDev = nullptr;
    NVSDK_NGX_VULKAN_RequiredExtensions(&ngxInstCount, &ngxInst, &ngxDevCount, &ngxDev);

    unsigned sdlCount = 0;
    SDL_Vulkan_GetInstanceExtensions(window, &sdlCount, nullptr);
    std::vector<const char*> instExts(sdlCount);
    SDL_Vulkan_GetInstanceExtensions(window, &sdlCount, instExts.data());
    for (unsigned i = 0; i < ngxInstCount; ++i) addUnique(instExts, ngxInst[i]);

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "raytracer-gpu";
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = uint32_t(instExts.size());
    ici.ppEnabledExtensionNames = instExts.data();
    if (vkCreateInstance(&ici, nullptr, &instance) != VK_SUCCESS) {
        error = "vkCreateInstance falló";
        return false;
    }
    if (!SDL_Vulkan_CreateSurface(window, instance, &surface)) {
        error = std::string("SDL_Vulkan_CreateSurface: ") + SDL_GetError();
        return false;
    }

    // 2) GPU NVIDIA (el portátil también tiene la Intel).
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(instance, &n, nullptr);
    std::vector<VkPhysicalDevice> devs(n);
    vkEnumeratePhysicalDevices(instance, &n, devs.data());
    for (auto d : devs) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(d, &p);
        if (p.vendorID == 0x10DE) {
            physical = d;
            std::printf("GPU: %s\n", p.deviceName);
            break;
        }
    }
    if (!physical) {
        error = "No hay GPU NVIDIA con Vulkan";
        return false;
    }

    // 3) Una cola para todo: cómputo (el ray tracing), transferencias y presentar.
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, nullptr);
    std::vector<VkQueueFamilyProperties> qf(n);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, qf.data());
    queueFamily = UINT32_MAX;
    for (uint32_t i = 0; i < n; ++i) {
        VkBool32 present = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(physical, i, surface, &present);
        if ((qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && (qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT) && present) {
            queueFamily = i;
            break;
        }
    }
    if (queueFamily == UINT32_MAX) {
        error = "No hay cola con gráficos, cómputo y presentación";
        return false;
    }

    // 4) Dispositivo: swapchain + ray tracing (estructuras de aceleración y ray query) + NGX.
    std::vector<const char*> devExts = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                                        VK_KHR_RAY_QUERY_EXTENSION_NAME,
                                        VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
                                        VK_EXT_MEMORY_BUDGET_EXTENSION_NAME};
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> avail(n);
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &n, avail.data());
    for (unsigned i = 0; i < ngxDevCount; ++i) {
        // NGX pide la versión EXT antigua de buffer_device_address; ya usamos la de Vulkan 1.2
        // y no se pueden activar las dos a la vez.
        if (std::strcmp(ngxDev[i], "VK_EXT_buffer_device_address") == 0) continue;
        bool found = false;
        for (auto& e : avail) found |= std::strcmp(e.extensionName, ngxDev[i]) == 0;
        if (found) addUnique(devExts, ngxDev[i]);
    }

    VkPhysicalDeviceRayQueryFeaturesKHR rq{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    rq.rayQuery = VK_TRUE;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR asf{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
    asf.accelerationStructure = VK_TRUE;
    asf.pNext = &rq;
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    f12.bufferDeviceAddress = VK_TRUE; // las estructuras de aceleración se direccionan por puntero
    f12.timelineSemaphore = VK_TRUE;
    f12.descriptorIndexing = VK_TRUE; // textures[]: elegir la textura con un número...
    f12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE; // ... distinto en cada píxel
    f12.pNext = &asf;
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    f2.features.shaderInt64 = VK_TRUE;
    f2.features.samplerAnisotropy = VK_TRUE;
    f2.features.textureCompressionBC = VK_TRUE;
    f2.features.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
    f2.pNext = &f12;

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = queueFamily;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.pNext = &f2;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = uint32_t(devExts.size());
    dci.ppEnabledExtensionNames = devExts.data();
    if (vkCreateDevice(physical, &dci, nullptr, &device) != VK_SUCCESS) {
        error = "vkCreateDevice falló (¿driver sin ray tracing?)";
        return false;
    }
    vkGetDeviceQueue(device, queueFamily, 0, &queue);

    VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    props2.pNext = &asProps;
    vkGetPhysicalDeviceProperties2(physical, &props2);

#define LOAD(fn) fn = reinterpret_cast<PFN_##fn>(vkGetDeviceProcAddr(device, #fn))
    LOAD(vkCreateAccelerationStructureKHR);
    LOAD(vkDestroyAccelerationStructureKHR);
    LOAD(vkGetAccelerationStructureBuildSizesKHR);
    LOAD(vkCmdBuildAccelerationStructuresKHR);
    LOAD(vkCmdWriteAccelerationStructuresPropertiesKHR);
    LOAD(vkCmdCopyAccelerationStructureKHR);
    LOAD(vkGetAccelerationStructureDeviceAddressKHR);
#undef LOAD

    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = queueFamily;
    VK_CHECK(vkCreateCommandPool(device, &pci, nullptr, &cmdPool));

    for (Frame& f : frames) {
        VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cai.commandPool = cmdPool;
        cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cai.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(device, &cai, &f.cmd));
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VK_CHECK(vkCreateFence(device, &fci, nullptr, &f.fence));
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_CHECK(vkCreateSemaphore(device, &sci, nullptr, &f.imageAvailable));
        VK_CHECK(vkCreateSemaphore(device, &sci, nullptr, &f.renderFinished));
    }

    // Modo de presentación. Con vsync, FIFO puro (el de antes) iba a saltos: si un fotograma
    // tarda un poco más que el refresco (10 ms con una pantalla de 120 Hz = 8.3 ms), espera al
    // siguiente refresco y se alternan fotogramas de 8 y 16 ms, con 2-3 de retraso en la
    // respuesta al ratón. MAILBOX sigue sin cortes (tearing) pero muestra siempre el último
    // fotograma terminado, sin esperar; si no existe, FIFO_RELAXED (sólo corta cuando llega
    // tarde, en vez de esperar un refresco entero). Sin vsync: IMMEDIATE, o MAILBOX.
    {
        uint32_t pm = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &pm, nullptr);
        std::vector<VkPresentModeKHR> modes(pm);
        vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &pm, modes.data());
        auto has = [&](VkPresentModeKHR m) { return std::find(modes.begin(), modes.end(), m) != modes.end(); };
        const VkPresentModeKHR order[2][3] = {
            {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_RELAXED_KHR, VK_PRESENT_MODE_FIFO_KHR},   // vsync
            {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_KHR}}; // sin
        for (VkPresentModeKHR m : order[vsync ? 0 : 1])
            if (has(m)) {
                presentMode = m;
                break;
            }
        const char* name = presentMode == VK_PRESENT_MODE_MAILBOX_KHR        ? "MAILBOX"
                           : presentMode == VK_PRESENT_MODE_IMMEDIATE_KHR    ? "IMMEDIATE"
                           : presentMode == VK_PRESENT_MODE_FIFO_RELAXED_KHR ? "FIFO_RELAXED"
                                                                             : "FIFO";
        std::printf("Presentación: %s\n", name);
    }
    if (!createSwapchain()) {
        error = "No se pudo crear la swapchain";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- swapchain

bool VkContext::createSwapchain() {
    VkSurfaceCapabilitiesKHR caps;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps);
    int w, h;
    SDL_Vulkan_GetDrawableSize(window, &w, &h);
    swapExtent = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent : VkExtent2D{uint32_t(w), uint32_t(h)};
    if (swapExtent.width == 0 || swapExtent.height == 0) return false; // ventana minimizada

    uint32_t n = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &n, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(n);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &n, formats.data());
    VkSurfaceFormatKHR fmt = formats[0];
    for (auto& f : formats) // el shader ya escribe sRGB: queremos un formato UNORM sin conversión
        if (f.format == VK_FORMAT_B8G8R8A8_UNORM) fmt = f;
    swapFormat = fmt.format;

    VkSwapchainCreateInfoKHR sci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sci.surface = surface;
    sci.minImageCount = std::max(caps.minImageCount, 3u);
    if (caps.maxImageCount) sci.minImageCount = std::min(sci.minImageCount, caps.maxImageCount);
    sci.imageFormat = fmt.format;
    sci.imageColorSpace = fmt.colorSpace;
    sci.imageExtent = swapExtent;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform = caps.currentTransform;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode = presentMode;
    sci.clipped = VK_TRUE;
    if (vkCreateSwapchainKHR(device, &sci, nullptr, &swapchain) != VK_SUCCESS) return false;
    vkGetSwapchainImagesKHR(device, swapchain, &n, nullptr);
    swapImages.resize(n);
    vkGetSwapchainImagesKHR(device, swapchain, &n, swapImages.data());
    return true;
}

void VkContext::destroySwapchain() {
    if (swapchain) vkDestroySwapchainKHR(device, swapchain, nullptr);
    swapchain = VK_NULL_HANDLE;
    swapImages.clear();
}

void VkContext::recreateSwapchain() {
    vkDeviceWaitIdle(device);
    destroySwapchain();
    while (!createSwapchain()) SDL_WaitEvent(nullptr); // minimizada: esperar
}

bool VkContext::beginFrame(uint32_t& swapIndex) {
    Frame& f = frames[frameSlot];
    vkWaitForFences(device, 1, &f.fence, VK_TRUE, UINT64_MAX);
    VkResult r = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, f.imageAvailable, VK_NULL_HANDLE, &swapIndex);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        recreateSwapchain();
        return false;
    }
    vkResetFences(device, 1, &f.fence);
    vkResetCommandBuffer(f.cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(f.cmd, &bi);
    return true;
}

void VkContext::endFrame(uint32_t swapIndex) {
    Frame& f = frames[frameSlot];
    vkEndCommandBuffer(f.cmd);
    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &f.imageAvailable;
    si.pWaitDstStageMask = &waitStage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &f.cmd;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &f.renderFinished;
    VK_CHECK(vkQueueSubmit(queue, 1, &si, f.fence));
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &f.renderFinished;
    pi.swapchainCount = 1;
    pi.pSwapchains = &swapchain;
    pi.pImageIndices = &swapIndex;
    VkResult r = vkQueuePresentKHR(queue, &pi);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) recreateSwapchain();
    frameSlot = (frameSlot + 1) % kFramesInFlight;
}

// ---------------------------------------------------------------- recursos

bool VkContext::hasMemoryType(uint32_t bits, VkMemoryPropertyFlags props) const {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(physical, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
        // (sin Resizable BAR hay un trozo así, de 256 MB: no se cuenta con él)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props && mp.memoryHeaps[mp.memoryTypes[i].heapIndex].size > (1ull << 30)) return true;
    return false;
}

uint32_t VkContext::findMemoryType(uint32_t bits, VkMemoryPropertyFlags props) const {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(physical, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props) return i;
    std::fprintf(stderr, "No hay tipo de memoria adecuado\n");
    std::abort();
}

VkDeviceSize VkContext::freeVideoMemory() const {
    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 mp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
    mp.pNext = &budget;
    vkGetPhysicalDeviceMemoryProperties2(physical, &mp);
    VkDeviceSize best = 0;
    for (uint32_t i = 0; i < mp.memoryProperties.memoryHeapCount; ++i)
        if ((mp.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) && budget.heapBudget[i] > budget.heapUsage[i])
            best = std::max(best, budget.heapBudget[i] - budget.heapUsage[i]);
    return best;
}

Buffer VkContext::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, Memory where) {
    const bool hostVisible = where != Memory::Device;
    Buffer b;
    b.size = size;
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = size;
    ci.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VK_CHECK(vkCreateBuffer(device, &ci, nullptr, &b.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, b.buffer, &req);
    VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.pNext = &flags;
    ai.allocationSize = req.size;
    constexpr VkMemoryPropertyFlags kHost = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkMemoryPropertyFlags props = hostVisible ? kHost : VkMemoryPropertyFlags(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (where == Memory::Shared && hasMemoryType(req.memoryTypeBits, kHost | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) props |= VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    ai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, props);
    VK_CHECK(vkAllocateMemory(device, &ai, nullptr, &b.memory));
    VK_CHECK(vkBindBufferMemory(device, b.buffer, b.memory, 0));
    VkBufferDeviceAddressInfo dai{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    dai.buffer = b.buffer;
    b.address = vkGetBufferDeviceAddress(device, &dai);
    if (hostVisible) VK_CHECK(vkMapMemory(device, b.memory, 0, size, 0, &b.mapped));
    return b;
}

void VkContext::destroyBuffer(Buffer& b) {
    if (b.mapped) vkUnmapMemory(device, b.memory);
    if (b.buffer) vkDestroyBuffer(device, b.buffer, nullptr);
    if (b.memory) vkFreeMemory(device, b.memory, nullptr);
    b = Buffer{};
}

Image VkContext::createImage(uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage, uint32_t depth) {
    Image img;
    img.width = w;
    img.height = h;
    img.depth = depth;
    img.format = format;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    ci.format = format;
    ci.extent = {w, h, depth};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    VK_CHECK(vkCreateImage(device, &ci, nullptr, &img.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device, img.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK_CHECK(vkAllocateMemory(device, &ai, nullptr, &img.memory));
    VK_CHECK(vkBindImageMemory(device, img.image, img.memory, 0));
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = img.image;
    vi.viewType = depth > 1 ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VK_CHECK(vkCreateImageView(device, &vi, nullptr, &img.view));
    return img;
}

void VkContext::destroyImage(Image& img) {
    if (img.view) vkDestroyImageView(device, img.view, nullptr);
    if (img.image) vkDestroyImage(device, img.image, nullptr);
    if (img.memory) vkFreeMemory(device, img.memory, nullptr);
    img = Image{};
}

VkCommandBuffer VkContext::beginOneShot() {
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = cmdPool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    VkCommandBuffer cmd;
    VK_CHECK(vkAllocateCommandBuffers(device, &cai, &cmd));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    return cmd;
}

void VkContext::endOneShot(VkCommandBuffer cmd) {
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    VK_CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
    vkQueueWaitIdle(queue);
    vkFreeCommandBuffers(device, cmdPool, 1, &cmd);
}

void VkContext::upload(Buffer& dst, const void* data, VkDeviceSize size) {
    Buffer staging = createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
    std::memcpy(staging.mapped, data, size);
    VkCommandBuffer cmd = beginOneShot();
    VkBufferCopy region{0, 0, size};
    vkCmdCopyBuffer(cmd, staging.buffer, dst.buffer, 1, &region);
    endOneShot(cmd);
    destroyBuffer(staging);
}

void VkContext::imageBarrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
                             VkPipelineStageFlags srcStage, VkAccessFlags srcAccess, VkPipelineStageFlags dstStage,
                             VkAccessFlags dstAccess) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = from;
    b.newLayout = to;
    b.srcAccessMask = srcAccess;
    b.dstAccessMask = dstAccess;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void VkContext::destroy() {
    if (device) {
        vkDeviceWaitIdle(device);
        for (Frame& f : frames) {
            if (f.fence) vkDestroyFence(device, f.fence, nullptr);
            if (f.imageAvailable) vkDestroySemaphore(device, f.imageAvailable, nullptr);
            if (f.renderFinished) vkDestroySemaphore(device, f.renderFinished, nullptr);
        }
        destroySwapchain();
        if (cmdPool) vkDestroyCommandPool(device, cmdPool, nullptr);
        vkDestroyDevice(device, nullptr);
    }
    if (surface) vkDestroySurfaceKHR(instance, surface, nullptr);
    if (instance) vkDestroyInstance(instance, nullptr);
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
    device = VK_NULL_HANDLE;
    instance = VK_NULL_HANDLE;
    window = nullptr;
}
