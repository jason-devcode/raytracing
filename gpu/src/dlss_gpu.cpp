#include "dlss_gpu.h"

#include "nvsdk_ngx_helpers.h"
#include "nvsdk_ngx_helpers_vk.h"
#include "nvsdk_ngx_vk.h"

#include <cstdio>

#ifndef DLSS_SNIPPET_DIR
#define DLSS_SNIPPET_DIR L"."
#endif

static const char* kProjectId = "6d1f3a52-8c4e-4b7a-9e21-3f0c5d8a7b14";

const char* dlssPresetName(DlssPreset p) {
    switch (p) {
        case DlssPreset::K: return "K (transformer)";
        case DlssPreset::M: return "M (transformer nuevo)";
        case DlssPreset::E: return "E (CNN)";
    }
    return "?";
}

const char* dlssModeName(DlssMode m) {
    switch (m) {
        case DlssMode::UltraPerformance: return "Ultra Performance";
        case DlssMode::Performance: return "Performance";
        case DlssMode::Balanced: return "Balanced";
        case DlssMode::Quality: return "Quality";
        case DlssMode::DLAA: return "DLAA";
    }
    return "?";
}

static NVSDK_NGX_PerfQuality_Value toNgx(DlssMode m) {
    switch (m) {
        case DlssMode::UltraPerformance: return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
        case DlssMode::Performance: return NVSDK_NGX_PerfQuality_Value_MaxPerf;
        case DlssMode::Balanced: return NVSDK_NGX_PerfQuality_Value_Balanced;
        case DlssMode::Quality: return NVSDK_NGX_PerfQuality_Value_MaxQuality;
        case DlssMode::DLAA: return NVSDK_NGX_PerfQuality_Value_DLAA;
    }
    return NVSDK_NGX_PerfQuality_Value_MaxPerf;
}

static NVSDK_NGX_Resource_VK resource(const Image& img, bool readWrite) {
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return NVSDK_NGX_Create_ImageView_Resource_VK(img.view, img.image, range, img.format, img.width, img.height,
                                                  readWrite);
}

bool DlssGpu::init(VkContext& ctx, std::string& error) {
    vk = &ctx;
    static const wchar_t* paths[] = {DLSS_SNIPPET_DIR};
    NVSDK_NGX_FeatureCommonInfo info{};
    info.PathListInfo.Path = paths;
    info.PathListInfo.Length = 1;
    NVSDK_NGX_Result r =
        NVSDK_NGX_VULKAN_Init_with_ProjectID(kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "2.0", L"./ngx_logs",
                                             vk->instance, vk->physical, vk->device, vkGetInstanceProcAddr,
                                             vkGetDeviceProcAddr, &info);
    if (NVSDK_NGX_FAILED(r)) {
        error = "NVSDK_NGX_VULKAN_Init falló";
        return false;
    }
    ngxReady = true;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetCapabilityParameters(&params))) {
        error = "No se pudieron leer las capacidades de NGX";
        return false;
    }
    int available = 0;
    NVSDK_NGX_Parameter_GetI(params, NVSDK_NGX_Parameter_SuperSampling_Available, &available);
    if (!available) {
        error = "DLSS no está disponible. ¿Está libnvidia-ngx-dlss.so junto al ejecutable?";
        return false;
    }
    return true;
}

bool DlssGpu::configure(uint32_t outW, uint32_t outH, DlssMode mode, std::string& error) {
    vkDeviceWaitIdle(vk->device);
    if (feature) {
        NVSDK_NGX_VULKAN_ReleaseFeature(feature);
        feature = nullptr;
    }
    vk->destroyImage(out);

    unsigned rw = 0, rh = 0, maxW, maxH, minW, minH;
    NVSDK_NGX_Result r = NGX_DLSS_GET_OPTIMAL_SETTINGS(params, outW, outH, toNgx(mode), &rw, &rh, &maxW, &maxH, &minW,
                                                       &minH, &sharpness);
    if (NVSDK_NGX_FAILED(r) || rw == 0 || rh == 0) {
        error = std::string("Modo DLSS no soportado: ") + dlssModeName(mode);
        return false;
    }
    renderW = rw;
    renderH = rh;
    out = vk->createImage(outW, outH, VK_FORMAT_R16G16B16A16_SFLOAT,
                          VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);

    // Motion vectors a resolución de render y sin jitter. El color es luz (HDR): la curva de color se
    // aplica después, en BloomPass.
    NVSDK_NGX_DLSS_Create_Params cp{};
    cp.Feature.InWidth = renderW;
    cp.Feature.InHeight = renderH;
    cp.Feature.InTargetWidth = outW;
    cp.Feature.InTargetHeight = outH;
    cp.Feature.InPerfQualityValue = toNgx(mode);
    cp.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_IsHDR;
    {
        const unsigned v = preset == DlssPreset::K   ? NVSDK_NGX_DLSS_Hint_Render_Preset_K
                           : preset == DlssPreset::M ? NVSDK_NGX_DLSS_Hint_Render_Preset_M
                                                     : NVSDK_NGX_DLSS_Hint_Render_Preset_E;
        for (const char* k : {NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
                              NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance,
                              NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance})
            NVSDK_NGX_Parameter_SetUI(params, k, v);
    }
    VkCommandBuffer cmd = vk->beginOneShot();
    r = NGX_VULKAN_CREATE_DLSS_EXT1(vk->device, cmd, 1, 1, &feature, params, &cp);
    vk->endOneShot(cmd);
    if (NVSDK_NGX_FAILED(r)) {
        error = "No se pudo crear DLSS";
        return false;
    }
    return true;
}

void DlssGpu::evaluate(VkCommandBuffer cmd, const Image& color, const Image& depth, const Image& motion, float jx,
                       float jy, bool reset) {
    // Las entradas las acaba de escribir el compute shader: esperar a que termine.
    for (const Image* img : {&color, &depth, &motion})
        VkContext::imageBarrier(cmd, img->image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    VkContext::imageBarrier(cmd, out.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_ACCESS_SHADER_WRITE_BIT);

    NVSDK_NGX_Resource_VK rc = resource(color, false), rd = resource(depth, false), rm = resource(motion, false);
    NVSDK_NGX_Resource_VK ro = resource(out, true);
    NVSDK_NGX_VK_DLSS_Eval_Params ep{};
    ep.Feature.pInColor = &rc;
    ep.Feature.pInOutput = &ro;
    ep.Feature.InSharpness = sharpness;
    ep.pInDepth = &rd;
    ep.pInMotionVectors = &rm;
    ep.InJitterOffsetX = jx;
    ep.InJitterOffsetY = jy;
    ep.InRenderSubrectDimensions = {renderW, renderH};
    ep.InReset = reset ? 1 : 0;
    ep.InMVScaleX = 1.0f;
    ep.InMVScaleY = 1.0f;
    NGX_VULKAN_EVALUATE_DLSS_EXT(cmd, feature, params, &ep);

    // Devolver las entradas a GENERAL para el siguiente fotograma.
    for (const Image* img : {&color, &depth, &motion})
        VkContext::imageBarrier(cmd, img->image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
                                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0);
}

void DlssGpu::destroy() {
    if (!vk) return;
    vkDeviceWaitIdle(vk->device);
    if (feature) NVSDK_NGX_VULKAN_ReleaseFeature(feature);
    if (params) NVSDK_NGX_VULKAN_DestroyParameters(params);
    if (ngxReady) NVSDK_NGX_VULKAN_Shutdown1(vk->device);
    vk->destroyImage(out);
    feature = nullptr;
    params = nullptr;
    ngxReady = false;
    vk = nullptr;
}
