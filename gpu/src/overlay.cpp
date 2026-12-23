#include "overlay.h"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

#ifndef RT_OVERLAY_SHADER_PATH
#define RT_OVERLAY_SHADER_PATH "overlay.spv"
#endif

namespace {

// Tamaños y colores del panel.
constexpr int kTitleSize = 14, kTextSize = 13;
constexpr int kPad = 10, kLineH = 18, kTitleH = 22, kColGap = 12, kRadius = 8;
constexpr uint8_t kBg[3] = {12, 14, 22};
constexpr float kBgAlpha = 0.68f;
constexpr uint8_t kTitleCol[3] = {255, 255, 255}, kKeyCol[3] = {255, 196, 90}, kDescCol[3] = {222, 226, 236},
                  kValueCol[3] = {120, 230, 160}, kBorder[3] = {70, 82, 115};

// Decodifica UTF-8 a puntos de código (para acentos, ñ, →, ×, …).
std::vector<uint32_t> utf8(const std::string& s) {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < s.size();) {
        uint8_t c = uint8_t(s[i]);
        uint32_t cp;
        int n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c >> 5) == 6) { cp = c & 0x1F; n = 2; }
        else if ((c >> 4) == 14) { cp = c & 0x0F; n = 3; }
        else { cp = c & 0x07; n = 4; }
        for (int k = 1; k < n && i + size_t(k) < s.size(); ++k) cp = (cp << 6) | (uint8_t(s[i + size_t(k)]) & 0x3F);
        out.push_back(cp);
        i += size_t(n);
    }
    return out;
}

int measure(FT_Face face, int px, const std::string& s) {
    FT_Set_Pixel_Sizes(face, 0, FT_UInt(px));
    int w = 0;
    for (uint32_t cp : utf8(s))
        if (FT_Load_Char(face, cp, FT_LOAD_DEFAULT) == 0) w += int(face->glyph->advance.x >> 6);
    return w;
}

} // namespace

bool Overlay::init(VkContext& ctx, std::string& error) {
    vk = &ctx;
    FT_Library lib;
    if (FT_Init_FreeType(&lib) != 0) {
        error = "No se pudo iniciar FreeType";
        return false;
    }
    ftLibrary = lib;
    const char* fonts[] = {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                           "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
                           "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"};
    FT_Face face = nullptr;
    for (const char* f : fonts)
        if (FT_New_Face(lib, f, 0, &face) == 0) break;
    if (!face) {
        error = "No se encontró ninguna fuente TrueType (DejaVu Sans, Ubuntu, Liberation)";
        return false;
    }
    ftFace = face;

    // Pipeline de composición: imagen final (lectura/escritura) + panel (lectura).
    VkDescriptorSetLayoutBinding b[2]{};
    for (uint32_t i = 0; i < 2; ++i) {
        b[i].binding = i;
        b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 2;
    lci.pBindings = b;
    VK_CHECK(vkCreateDescriptorSetLayout(vk->device, &lci, nullptr, &setLayout));
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = 1;
    pci.poolSizeCount = 1;
    pci.pPoolSizes = &ps;
    VK_CHECK(vkCreateDescriptorPool(vk->device, &pci, nullptr, &pool));
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &setLayout;
    VK_CHECK(vkAllocateDescriptorSets(vk->device, &ai, &set));

    std::ifstream f(RT_OVERLAY_SHADER_PATH, std::ios::binary | std::ios::ate);
    if (!f) {
        error = std::string("No se encontró el shader ") + RT_OVERLAY_SHADER_PATH;
        return false;
    }
    std::vector<uint32_t> code(size_t(f.tellg()) / 4);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(code.data()), std::streamsize(code.size() * 4));
    VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smci.codeSize = code.size() * 4;
    smci.pCode = code.data();
    VkShaderModule module;
    VK_CHECK(vkCreateShaderModule(vk->device, &smci, nullptr, &module));
    VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 6 * sizeof(int32_t)};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &setLayout;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pr;
    VK_CHECK(vkCreatePipelineLayout(vk->device, &plci, nullptr, &pipeLayout));
    VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpci.stage.module = module;
    cpci.stage.pName = "main";
    cpci.layout = pipeLayout;
    VK_CHECK(vkCreateComputePipelines(vk->device, VK_NULL_HANDLE, 1, &cpci, nullptr, &pipeline));
    vkDestroyShaderModule(vk->device, module, nullptr);
    return true;
}

void Overlay::setContent(const std::string& t, const std::vector<Row>& r) {
    bool same = t == title && r.size() == rows.size();
    for (size_t i = 0; same && i < r.size(); ++i)
        same = r[i].key == rows[i].key && r[i].desc == rows[i].desc && r[i].value == rows[i].value;
    if (same && !pixels.empty()) return;
    title = t;
    rows = r;
    rasterize();
    dirty = true;
}

// ---------------------------------------------------------------- dibujo del panel en la CPU

void Overlay::rasterize() {
    FT_Face face = static_cast<FT_Face>(ftFace);
    // 1) Medir: ancho de la columna de teclas y de la de descripciones.
    int keyW = 0, descW = 0;
    for (const Row& r : rows) {
        keyW = std::max(keyW, measure(face, kTextSize, r.key));
        int w = measure(face, kTextSize, r.desc);
        if (!r.value.empty()) w += measure(face, kTextSize, "   " + r.value);
        descW = std::max(descW, w);
    }
    int titleW = measure(face, kTitleSize, title);
    panelW = uint32_t(std::max(2 * kPad + keyW + kColGap + descW, 2 * kPad + titleW));
    // Sin filas (etiqueta plegada) el panel es sólo el título.
    panelH = rows.empty() ? uint32_t(2 * kPad + kTitleSize + 4)
                          : uint32_t(2 * kPad + kTitleH + int(rows.size()) * kLineH - 4);

    // 2) Fondo semitransparente con esquinas redondeadas y un borde fino.
    pixels.assign(size_t(panelW) * panelH * 4, 0);
    auto px = [&](int x, int y) { return &pixels[(size_t(y) * panelW + size_t(x)) * 4]; };
    for (int y = 0; y < int(panelH); ++y)
        for (int x = 0; x < int(panelW); ++x) {
            // Distancia a la esquina redondeada más cercana (0 dentro del rectángulo interior).
            float cx = float(std::clamp(x, kRadius, int(panelW) - 1 - kRadius));
            float cy = float(std::clamp(y, kRadius, int(panelH) - 1 - kRadius));
            float d = std::hypot(float(x) - cx, float(y) - cy);
            float inside = std::clamp(float(kRadius) + 0.5f - d, 0.0f, 1.0f); // borde suavizado
            if (inside <= 0.0f) continue;
            bool border = d > float(kRadius) - 1.0f || x == 0 || y == 0 || x == int(panelW) - 1 || y == int(panelH) - 1;
            const uint8_t* c = border ? kBorder : kBg;
            uint8_t* p = px(x, y);
            p[0] = c[0]; p[1] = c[1]; p[2] = c[2];
            p[3] = uint8_t(255.0f * (border ? 0.95f : kBgAlpha) * inside);
        }

    // 3) Texto: cada glifo es un mapa de cobertura (0..255) que se mezcla sobre el fondo.
    auto drawText = [&](const std::string& s, int px0, int baseline, int size, const uint8_t col[3]) {
        FT_Set_Pixel_Sizes(face, 0, FT_UInt(size));
        int pen = px0;
        for (uint32_t cp : utf8(s)) {
            if (FT_Load_Char(face, cp, FT_LOAD_RENDER) != 0) continue;
            FT_GlyphSlot g = face->glyph;
            for (unsigned gy = 0; gy < g->bitmap.rows; ++gy)
                for (unsigned gx = 0; gx < g->bitmap.width; ++gx) {
                    int x = pen + g->bitmap_left + int(gx), y = baseline - g->bitmap_top + int(gy);
                    if (x < 0 || y < 0 || x >= int(panelW) || y >= int(panelH)) continue;
                    float a = g->bitmap.buffer[gy * unsigned(g->bitmap.pitch) + gx] / 255.0f;
                    if (a <= 0.0f) continue;
                    uint8_t* p = px(x, y);
                    for (int k = 0; k < 3; ++k) p[k] = uint8_t(float(p[k]) * (1.0f - a) + float(col[k]) * a);
                    p[3] = uint8_t(float(p[3]) * (1.0f - a) + 255.0f * a);
                }
            pen += int(g->advance.x >> 6);
        }
        return pen;
    };
    drawText(title, kPad, kPad + kTitleSize, kTitleSize, kTitleCol);
    int y = kPad + kTitleH + kTextSize - 2;
    for (const Row& r : rows) {
        drawText(r.key, kPad, y, kTextSize, kKeyCol);
        int x = drawText(r.desc, kPad + keyW + kColGap, y, kTextSize, kDescCol);
        if (!r.value.empty()) drawText("   " + r.value, x, y, kTextSize, kValueCol);
        y += kLineH;
    }
}

// Sube los píxeles del panel a la GPU (sólo cuando cambian: con comandos de un solo uso).
void Overlay::upload() {
    if (panelImg.width != panelW || panelImg.height != panelH) {
        vkDeviceWaitIdle(vk->device);
        vk->destroyImage(panelImg);
        panelImg = vk->createImage(panelW, panelH, VK_FORMAT_R8G8B8A8_UNORM,
                                   VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        writeDescriptors();
    }
    Buffer staging = vk->createBuffer(pixels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
    std::memcpy(staging.mapped, pixels.data(), pixels.size());
    VkCommandBuffer cmd = vk->beginOneShot();
    VkContext::imageBarrier(cmd, panelImg.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {panelW, panelH, 1};
    vkCmdCopyBufferToImage(cmd, staging.buffer, panelImg.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    VkContext::imageBarrier(cmd, panelImg.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    vk->endOneShot(cmd);
    vk->destroyBuffer(staging);
    dirty = false;
}

void Overlay::writeDescriptors() {
    if (!target.view || !panelImg.view) return;
    VkDescriptorImageInfo ii[2] = {{VK_NULL_HANDLE, target.view, VK_IMAGE_LAYOUT_GENERAL},
                                   {VK_NULL_HANDLE, panelImg.view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet wr[2]{};
    for (uint32_t i = 0; i < 2; ++i) {
        wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wr[i].dstSet = set;
        wr[i].dstBinding = i;
        wr[i].descriptorCount = 1;
        wr[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        wr[i].pImageInfo = &ii[i];
    }
    vkUpdateDescriptorSets(vk->device, 2, wr, 0, nullptr);
}

// ---------------------------------------------------------------- presentación

void Overlay::present(VkCommandBuffer cmd, const Image& src, VkImage swapImage, VkExtent2D extent) {
    if (dirty && !pixels.empty()) upload();
    if (target.width != extent.width || target.height != extent.height) {
        vkDeviceWaitIdle(vk->device);
        vk->destroyImage(target);
        target = vk->createImage(extent.width, extent.height, VK_FORMAT_R16G16B16A16_SFLOAT,
                                 VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                     VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        writeDescriptors();
    }
    auto blit = [&](VkImage from, int fw, int fh, VkImage to, int tw, int th, VkFilter filter) {
        VkImageBlit b{};
        b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        b.srcOffsets[1] = {fw, fh, 1};
        b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        b.dstOffsets[1] = {tw, th, 1};
        vkCmdBlitImage(cmd, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b,
                       filter);
    };
    const int W = int(extent.width), H = int(extent.height);

    // 1) La imagen del render, estirada a la resolución de la ventana.
    VkContext::imageBarrier(cmd, src.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    VkContext::imageBarrier(cmd, target.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_ACCESS_TRANSFER_WRITE_BIT);
    blit(src.image, int(src.width), int(src.height), target.image, W, H, VK_FILTER_LINEAR);
    VkContext::imageBarrier(cmd, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0);

    // 2) El panel encima (si está visible).
    if (shown && panelImg.view) {
        VkContext::imageBarrier(cmd, target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        int32_t pc[6] = {16, 16, int32_t(panelW), int32_t(panelH), W, H};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeLayout, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cmd, pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        vkCmdDispatch(cmd, (panelW + 7) / 8, (panelH + 7) / 8, 1);
        VkContext::imageBarrier(cmd, target.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    } else {
        VkContext::imageBarrier(cmd, target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_ACCESS_TRANSFER_READ_BIT);
    }

    // 3) A la swapchain (mismo tamaño: copia directa) y lista para presentar.
    VkContext::imageBarrier(cmd, swapImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_ACCESS_TRANSFER_WRITE_BIT);
    blit(target.image, W, H, swapImage, W, H, VK_FILTER_NEAREST);
    VkContext::imageBarrier(cmd, swapImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                            VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
}

void Overlay::destroy() {
    if (!vk) return;
    vkDeviceWaitIdle(vk->device);
    vk->destroyImage(panelImg);
    vk->destroyImage(target);
    vkDestroyPipeline(vk->device, pipeline, nullptr);
    vkDestroyPipelineLayout(vk->device, pipeLayout, nullptr);
    vkDestroyDescriptorPool(vk->device, pool, nullptr);
    vkDestroyDescriptorSetLayout(vk->device, setLayout, nullptr);
    if (ftFace) FT_Done_Face(static_cast<FT_Face>(ftFace));
    if (ftLibrary) FT_Done_FreeType(static_cast<FT_Library>(ftLibrary));
    vk = nullptr;
}
