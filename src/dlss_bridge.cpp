#include "dlss_bridge.h"

#include <vulkan/vulkan.h>
#include "nvsdk_ngx_vk.h"
#include "nvsdk_ngx_helpers.h"
#include "nvsdk_ngx_helpers_vk.h"

#include <cstring>
#include <cstdio>

#ifndef DLSS_SNIPPET_DIR
#define DLSS_SNIPPET_DIR L"."
#endif

// GUID arbitrario que identifica este proyecto ante NGX (motor "custom").
static const char* kProjectId = "6d1f3a52-8c4e-4b7a-9e21-3f0c5d8a7b14";

const char* dlssQualityName(DlssQuality q) {
    switch (q) {
        case DlssQuality::UltraPerformance: return "Ultra Performance";
        case DlssQuality::Performance: return "Performance";
        case DlssQuality::Balanced: return "Balanced";
        case DlssQuality::Quality: return "Quality";
        case DlssQuality::DLAA: return "DLAA";
    }
    return "?";
}

static NVSDK_NGX_PerfQuality_Value toNgx(DlssQuality q) {
    switch (q) {
        case DlssQuality::UltraPerformance: return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
        case DlssQuality::Performance: return NVSDK_NGX_PerfQuality_Value_MaxPerf;
        case DlssQuality::Balanced: return NVSDK_NGX_PerfQuality_Value_Balanced;
        case DlssQuality::Quality: return NVSDK_NGX_PerfQuality_Value_MaxQuality;
        case DlssQuality::DLAA: return NVSDK_NGX_PerfQuality_Value_DLAA;
    }
    return NVSDK_NGX_PerfQuality_Value_Balanced;
}

// ---------------------------------------------------------------- half <-> float
// Las texturas de entrada van en 16 bits por canal (formato "half"), como en un motor real.

static uint16_t floatToHalf(float f) {
    uint32_t x;
    std::memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000;
    int32_t exp = int32_t((x >> 23) & 0xFF) - 127 + 15;
    uint32_t mant = x & 0x7FFFFF;
    if (exp <= 0) { // subnormal o cero
        if (exp < -10) return uint16_t(sign);
        mant |= 0x800000;
        uint32_t shift = uint32_t(14 - exp);
        uint32_t h = mant >> shift;
        if ((mant >> (shift - 1)) & 1) h += 1;
        return uint16_t(sign | h);
    }
    if (exp >= 31) return uint16_t(sign | 0x7C00); // infinito
    uint32_t h = sign | (uint32_t(exp) << 10) | (mant >> 13);
    if (mant & 0x1000) h += 1; // redondeo
    return uint16_t(h);
}

// ---------------------------------------------------------------- Implementación

struct GpuImage {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    int width = 0, height = 0;
    NVSDK_NGX_Resource_VK ngx() const {
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        return NVSDK_NGX_Create_ImageView_Resource_VK(view, image, range, format, unsigned(width),
                                                      unsigned(height), false);
    }
};

struct GpuBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDeviceSize size = 0;
    bool needsInvalidate = false; // memoria cacheada pero no coherente
};

struct DlssUpscaler::Impl {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queueFamily = 0;
    VkCommandPool cmdPool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;

    bool ngxReady = false;
    NVSDK_NGX_Parameter* params = nullptr;
    NVSDK_NGX_Handle* feature = nullptr;

    int renderW = 0, renderH = 0, outW = 0, outH = 0;
    float sharpness = 0.0f;
    GpuImage color, depth, motion, output;
    GpuBuffer upload, readback;
    bool inFlight = false; // hay un fotograma enviado a la GPU que aún no se ha recogido

    ~Impl() { shutdown(); }

    // ---------- utilidades Vulkan

    uint32_t findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags props) {
        VkPhysicalDeviceMemoryProperties mp;
        vkGetPhysicalDeviceMemoryProperties(physical, &mp);
        for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
            if ((typeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props) return i;
        return UINT32_MAX;
    }

    bool createImage(GpuImage& img, int w, int h, VkFormat fmt, VkImageUsageFlags usage) {
        img.width = w;
        img.height = h;
        img.format = fmt;
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = fmt;
        ci.extent = {uint32_t(w), uint32_t(h), 1};
        ci.mipLevels = 1;
        ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = usage;
        ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vkCreateImage(device, &ci, nullptr, &img.image) != VK_SUCCESS) return false;
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(device, img.image, &req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (vkAllocateMemory(device, &ai, nullptr, &img.memory) != VK_SUCCESS) return false;
        vkBindImageMemory(device, img.image, img.memory, 0);
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = img.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = fmt;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        return vkCreateImageView(device, &vi, nullptr, &img.view) == VK_SUCCESS;
    }

    void destroyImage(GpuImage& img) {
        if (img.view) vkDestroyImageView(device, img.view, nullptr);
        if (img.image) vkDestroyImage(device, img.image, nullptr);
        if (img.memory) vkFreeMemory(device, img.memory, nullptr);
        img = GpuImage{};
    }

    // forReadback: la CPU va a LEER este buffer. Leer memoria no cacheada es lentísimo
    // (cientos de ms para 16 MB), así que pedimos memoria HOST_CACHED.
    bool createBuffer(GpuBuffer& buf, VkDeviceSize size, VkBufferUsageFlags usage, bool forReadback = false) {
        buf.size = size;
        VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        ci.size = size;
        ci.usage = usage;
        if (vkCreateBuffer(device, &ci, nullptr, &buf.buffer) != VK_SUCCESS) return false;
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(device, buf.buffer, &req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size;
        const VkMemoryPropertyFlags visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
        const VkMemoryPropertyFlags coherent = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        const VkMemoryPropertyFlags cached = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
        ai.memoryTypeIndex = UINT32_MAX;
        if (forReadback) {
            ai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, visible | coherent | cached);
            if (ai.memoryTypeIndex == UINT32_MAX) {
                ai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, visible | cached);
                buf.needsInvalidate = ai.memoryTypeIndex != UINT32_MAX;
            }
        }
        if (ai.memoryTypeIndex == UINT32_MAX) ai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, visible | coherent);
        if (vkAllocateMemory(device, &ai, nullptr, &buf.memory) != VK_SUCCESS) return false;
        vkBindBufferMemory(device, buf.buffer, buf.memory, 0);
        return vkMapMemory(device, buf.memory, 0, size, 0, &buf.mapped) == VK_SUCCESS;
    }

    void destroyBuffer(GpuBuffer& buf) {
        if (buf.mapped) vkUnmapMemory(device, buf.memory);
        if (buf.buffer) vkDestroyBuffer(device, buf.buffer, nullptr);
        if (buf.memory) vkFreeMemory(device, buf.memory, nullptr);
        buf = GpuBuffer{};
    }

    void beginCmd() {
        vkResetCommandBuffer(cmd, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi);
    }

    bool submitAndWait() {
        vkEndCommandBuffer(cmd);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        vkResetFences(device, 1, &fence);
        if (vkQueueSubmit(queue, 1, &si, fence) != VK_SUCCESS) return false;
        return vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
    }

    static void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to,
                        VkAccessFlags srcAccess, VkAccessFlags dstAccess) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.oldLayout = from;
        b.newLayout = to;
        b.srcAccessMask = srcAccess;
        b.dstAccessMask = dstAccess;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = img;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &b);
    }

    // ---------- arranque

    bool init(std::string& err) {
        // 1) NGX nos dice qué extensiones de Vulkan necesita DLSS.
        unsigned instExtCount = 0, devExtCount = 0;
        const char** instExts = nullptr;
        const char** devExts = nullptr;
        NVSDK_NGX_VULKAN_RequiredExtensions(&instExtCount, &instExts, &devExtCount, &devExts);

        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "cpu-raytracer-dlss";
        app.apiVersion = VK_API_VERSION_1_2;
        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ici.pApplicationInfo = &app;
        ici.enabledExtensionCount = instExtCount;
        ici.ppEnabledExtensionNames = instExts;
        if (vkCreateInstance(&ici, nullptr, &instance) != VK_SUCCESS) {
            err = "vkCreateInstance falló";
            return false;
        }

        // 2) Elegimos la GPU NVIDIA (en un portátil también está la Intel).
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
            err = "No se encontró una GPU NVIDIA con Vulkan";
            return false;
        }

        // 3) Una cola que admita cómputo y transferencias.
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, nullptr);
        std::vector<VkQueueFamilyProperties> qf(n);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &n, qf.data());
        queueFamily = UINT32_MAX;
        for (uint32_t i = 0; i < n; ++i)
            if ((qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && (qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) {
                queueFamily = i;
                break;
            }
        if (queueFamily == UINT32_MAX) {
            err = "No hay cola gráfica/cómputo";
            return false;
        }

        // 4) Dispositivo lógico con las extensiones que pide NGX (sólo las que existen).
        vkEnumerateDeviceExtensionProperties(physical, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> avail(n);
        vkEnumerateDeviceExtensionProperties(physical, nullptr, &n, avail.data());
        std::vector<const char*> enabled;
        for (unsigned i = 0; i < devExtCount; ++i) {
            bool found = false;
            for (auto& e : avail) found |= std::strcmp(e.extensionName, devExts[i]) == 0;
            if (found) enabled.push_back(devExts[i]);
            else std::printf("Aviso: extensión de dispositivo no disponible: %s\n", devExts[i]);
        }

        VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        f2.pNext = &f12;
        vkGetPhysicalDeviceFeatures2(physical, &f2);
        VkPhysicalDeviceVulkan12Features want12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        want12.bufferDeviceAddress = f12.bufferDeviceAddress;
        want12.timelineSemaphore = f12.timelineSemaphore;

        float prio = 1.0f;
        VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qci.queueFamilyIndex = queueFamily;
        qci.queueCount = 1;
        qci.pQueuePriorities = &prio;
        VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dci.pNext = &want12;
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        dci.enabledExtensionCount = uint32_t(enabled.size());
        dci.ppEnabledExtensionNames = enabled.data();
        if (vkCreateDevice(physical, &dci, nullptr, &device) != VK_SUCCESS) {
            err = "vkCreateDevice falló";
            return false;
        }
        vkGetDeviceQueue(device, queueFamily, 0, &queue);

        VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pci.queueFamilyIndex = queueFamily;
        vkCreateCommandPool(device, &pci, nullptr, &cmdPool);
        VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cai.commandPool = cmdPool;
        cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cai.commandBufferCount = 1;
        vkAllocateCommandBuffers(device, &cai, &cmd);
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        vkCreateFence(device, &fci, nullptr, &fence);

        // 5) Inicializar NGX. Le indicamos dónde buscar libnvidia-ngx-dlss.so además
        //    de la carpeta del ejecutable.
        static const wchar_t* paths[] = {DLSS_SNIPPET_DIR};
        NVSDK_NGX_FeatureCommonInfo info{};
        info.PathListInfo.Path = paths;
        info.PathListInfo.Length = 1;
        NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_Init_with_ProjectID(
            kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0", L"./ngx_logs", instance, physical, device,
            vkGetInstanceProcAddr, vkGetDeviceProcAddr, &info);
        if (NVSDK_NGX_FAILED(r)) {
            err = "NVSDK_NGX_VULKAN_Init falló (código 0x" + toHex(r) + ")";
            return false;
        }
        ngxReady = true;

        // 6) ¿Está DLSS disponible en esta GPU/driver?
        if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetCapabilityParameters(&params))) {
            err = "No se pudieron leer las capacidades de NGX";
            return false;
        }
        int available = 0;
        NVSDK_NGX_Parameter_GetI(params, NVSDK_NGX_Parameter_SuperSampling_Available, &available);
        if (!available) {
            int initResult = 0;
            NVSDK_NGX_Parameter_GetI(params, NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &initResult);
            err = "DLSS no está disponible (FeatureInitResult 0x" + toHex(uint32_t(initResult)) +
                  "). ¿Está libnvidia-ngx-dlss.so junto al ejecutable?";
            return false;
        }
        return true;
    }

    static std::string toHex(uint32_t v) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%08X", v);
        return buf;
    }

    // ---------- recursos por resolución

    void releaseSized() {
        if (device) vkDeviceWaitIdle(device);
        inFlight = false;
        if (feature) {
            NVSDK_NGX_VULKAN_ReleaseFeature(feature);
            feature = nullptr;
        }
        destroyImage(color);
        destroyImage(depth);
        destroyImage(motion);
        destroyImage(output);
        destroyBuffer(upload);
        destroyBuffer(readback);
    }

    bool configure(int ow, int oh, DlssQuality q, std::string& err) {
        releaseSized();
        outW = ow;
        outH = oh;

        // DLSS nos dice a qué resolución renderizar para cada modo de calidad.
        unsigned rw = 0, rh = 0, maxW, maxH, minW, minH;
        NVSDK_NGX_Result r = NGX_DLSS_GET_OPTIMAL_SETTINGS(params, unsigned(ow), unsigned(oh), toNgx(q), &rw, &rh,
                                                           &maxW, &maxH, &minW, &minH, &sharpness);
        if (NVSDK_NGX_FAILED(r) || rw == 0 || rh == 0) {
            err = std::string("Modo de calidad no soportado: ") + dlssQualityName(q);
            return false;
        }
        std::printf("DLSS %s, salida %dx%d: render óptimo %ux%u (mínimo %ux%u)\n", dlssQualityName(q), ow, oh, rw, rh,
                    minW, minH);
        renderW = int(rw);
        renderH = int(rh);

        const VkImageUsageFlags in = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        bool ok = createImage(color, renderW, renderH, VK_FORMAT_R16G16B16A16_SFLOAT, in) &&
                  createImage(depth, renderW, renderH, VK_FORMAT_R32_SFLOAT, in) &&
                  createImage(motion, renderW, renderH, VK_FORMAT_R16G16_SFLOAT, in) &&
                  // La salida va directamente en RGBA de 8 bits: así la descarga es una copia, sin conversiones.
                  createImage(output, outW, outH, VK_FORMAT_R8G8B8A8_UNORM,
                              VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT) &&
                  createBuffer(upload, uploadSize(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT) &&
                  createBuffer(readback, VkDeviceSize(outW) * outH * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
        if (!ok) {
            err = "No se pudieron crear las imágenes/buffers de Vulkan";
            return false;
        }

        // Crear la "feature" DLSS. Flags:
        //   MVLowRes: los motion vectors vienen a resolución de render (no de salida).
        //   No usamos IsHDR: le pasamos color ya tonemapeado en [0,1].
        //   No MVJittered: los motion vectors se calculan desde el centro del píxel, sin jitter.
        NVSDK_NGX_DLSS_Create_Params cp{};
        cp.Feature.InWidth = unsigned(renderW);
        cp.Feature.InHeight = unsigned(renderH);
        cp.Feature.InTargetWidth = unsigned(outW);
        cp.Feature.InTargetHeight = unsigned(outH);
        cp.Feature.InPerfQualityValue = toNgx(q);
        cp.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;

        beginCmd();
        r = NGX_VULKAN_CREATE_DLSS_EXT1(device, cmd, 1, 1, &feature, params, &cp);
        if (!submitAndWait() || NVSDK_NGX_FAILED(r)) {
            err = "No se pudo crear DLSS (código 0x" + toHex(r) + ")";
            return false;
        }
        return true;
    }

    VkDeviceSize colorBytes() const { return VkDeviceSize(renderW) * renderH * 8; }
    VkDeviceSize depthBytes() const { return VkDeviceSize(renderW) * renderH * 4; }
    VkDeviceSize motionBytes() const { return VkDeviceSize(renderW) * renderH * 4; }
    VkDeviceSize uploadSize() const { return colorBytes() + depthBytes() + motionBytes(); }

    // ---------- por fotograma

    // Fase 1: sube el fotograma y encola el trabajo en la GPU, SIN esperar a que termine.
    // Mientras la GPU ejecuta DLSS, la CPU puede ir trazando el fotograma siguiente.
    bool submit(const FrameBuffers& in, float jx, float jy, bool reset, std::string& err) {
        if (inFlight && !finish(nullptr, err)) return false;
        if (in.width != renderW || in.height != renderH) {
            err = "El fotograma no tiene la resolución de render esperada";
            return false;
        }
        const size_t px = size_t(renderW) * renderH;

        // 1) CPU -> buffer visible por la GPU (convirtiendo a half donde toca).
        auto* c16 = static_cast<uint16_t*>(upload.mapped);
        for (size_t i = 0; i < px * 4; ++i) c16[i] = floatToHalf(in.color[i]);
        auto* d32 = reinterpret_cast<float*>(static_cast<uint8_t*>(upload.mapped) + colorBytes());
        std::memcpy(d32, in.depth.data(), px * 4);
        auto* m16 = reinterpret_cast<uint16_t*>(static_cast<uint8_t*>(upload.mapped) + colorBytes() + depthBytes());
        for (size_t i = 0; i < px * 2; ++i) m16[i] = floatToHalf(in.motion[i]);

        beginCmd();

        // 2) buffer -> imágenes de entrada.
        auto copyIn = [&](GpuImage& img, VkDeviceSize offset) {
            barrier(cmd, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                    VK_ACCESS_TRANSFER_WRITE_BIT);
            VkBufferImageCopy region{};
            region.bufferOffset = offset;
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {uint32_t(img.width), uint32_t(img.height), 1};
            vkCmdCopyBufferToImage(cmd, upload.buffer, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            barrier(cmd, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
        };
        copyIn(color, 0);
        copyIn(depth, colorBytes());
        copyIn(motion, colorBytes() + depthBytes());
        barrier(cmd, output.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0,
                VK_ACCESS_SHADER_WRITE_BIT);

        // 3) DLSS.
        NVSDK_NGX_Resource_VK rColor = color.ngx(), rDepth = depth.ngx(), rMotion = motion.ngx();
        NVSDK_NGX_Resource_VK rOut = output.ngx();
        rOut.ReadWrite = true;
        NVSDK_NGX_VK_DLSS_Eval_Params ep{};
        ep.Feature.pInColor = &rColor;
        ep.Feature.pInOutput = &rOut;
        ep.Feature.InSharpness = sharpness;
        ep.pInDepth = &rDepth;
        ep.pInMotionVectors = &rMotion;
        ep.InJitterOffsetX = jx;
        ep.InJitterOffsetY = jy;
        ep.InRenderSubrectDimensions = {unsigned(renderW), unsigned(renderH)};
        ep.InReset = reset ? 1 : 0;
        ep.InMVScaleX = 1.0f; // nuestros vectores ya están en píxeles de render
        ep.InMVScaleY = 1.0f;
        NVSDK_NGX_Result r = NGX_VULKAN_EVALUATE_DLSS_EXT(cmd, feature, params, &ep);

        // 4) salida -> buffer de lectura.
        barrier(cmd, output.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {uint32_t(outW), uint32_t(outH), 1};
        vkCmdCopyImageToBuffer(cmd, output.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr,
                             0, nullptr);

        if (NVSDK_NGX_FAILED(r)) {
            vkEndCommandBuffer(cmd);
            err = "DLSS Evaluate falló (código 0x" + toHex(r) + ")";
            return false;
        }
        vkEndCommandBuffer(cmd);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        vkResetFences(device, 1, &fence);
        if (vkQueueSubmit(queue, 1, &si, fence) != VK_SUCCESS) {
            err = "Falló el envío a la GPU";
            return false;
        }
        inFlight = true;
        return true;
    }

    // Fase 2: espera a la GPU y copia el resultado (RGBA8) en out. out puede ser nullptr.
    bool finish(std::vector<uint8_t>* out, std::string& err) {
        if (!inFlight) {
            err = "No hay ningún fotograma en la GPU";
            return false;
        }
        inFlight = false;
        if (vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
            err = "Falló la espera a la GPU";
            return false;
        }
        if (!out) return true;
        // Copiar el resultado (ya en RGBA8).
        if (readback.needsInvalidate) {
            VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
            range.memory = readback.memory;
            range.size = VK_WHOLE_SIZE;
            vkInvalidateMappedMemoryRanges(device, 1, &range);
        }
        out->resize(size_t(outW) * outH * 4);
        std::memcpy(out->data(), readback.mapped, out->size());
        return true;
    }

    void shutdown() {
        releaseSized();
        if (params) {
            NVSDK_NGX_VULKAN_DestroyParameters(params);
            params = nullptr;
        }
        if (ngxReady) {
            NVSDK_NGX_VULKAN_Shutdown1(device);
            ngxReady = false;
        }
        if (fence) vkDestroyFence(device, fence, nullptr);
        if (cmdPool) vkDestroyCommandPool(device, cmdPool, nullptr);
        if (device) vkDestroyDevice(device, nullptr);
        if (instance) vkDestroyInstance(instance, nullptr);
        fence = VK_NULL_HANDLE;
        cmdPool = VK_NULL_HANDLE;
        device = VK_NULL_HANDLE;
        instance = VK_NULL_HANDLE;
    }
};

DlssUpscaler::DlssUpscaler() : impl(new Impl) {}
DlssUpscaler::~DlssUpscaler() = default;
bool DlssUpscaler::init(std::string& e) { return impl->init(e); }
bool DlssUpscaler::configure(int w, int h, DlssQuality q, std::string& e) { return impl->configure(w, h, q, e); }
int DlssUpscaler::renderWidth() const { return impl->renderW; }
int DlssUpscaler::renderHeight() const { return impl->renderH; }
int DlssUpscaler::outputWidth() const { return impl->outW; }
int DlssUpscaler::outputHeight() const { return impl->outH; }
bool DlssUpscaler::submit(const FrameBuffers& in, float jx, float jy, bool reset, std::string& e) {
    return impl->submit(in, jx, jy, reset, e);
}
bool DlssUpscaler::finish(std::vector<uint8_t>& out, std::string& e) { return impl->finish(&out, e); }
bool DlssUpscaler::inFlight() const { return impl->inFlight; }
bool DlssUpscaler::upscale(const FrameBuffers& in, float jx, float jy, bool reset, std::vector<uint8_t>& out,
                           std::string& e) {
    return impl->submit(in, jx, jy, reset, e) && impl->finish(&out, e);
}
