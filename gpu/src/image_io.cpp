#include "image_io.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

// half (float de 16 bits) -> float, para leer la imagen RGBA16F de la GPU.
static float halfToFloat(uint16_t h) {
    const uint32_t sign = uint32_t(h >> 15) << 31, exp = (h >> 10) & 0x1f, man = h & 0x3ff;
    uint32_t bits;
    if (exp == 0) {
        if (man == 0) bits = sign;
        else { // subnormal
            float f = std::ldexp(float(man), -24);
            return (h >> 15) ? -f : f;
        }
    } else if (exp == 31) {
        bits = sign | 0x7f800000u | (man << 13);
    } else {
        bits = sign | ((exp + 112) << 23) | (man << 13);
    }
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

// Copia una imagen RGBA16F (en layout GENERAL) a la CPU y la guarda como PPM de 8 bits.
// Sólo para el benchmark: espera a que la GPU termine.
bool saveImagePpm(VkContext& vk, const Image& img, const std::string& path) {
    vkDeviceWaitIdle(vk.device);
    const size_t bytes = size_t(img.width) * img.height * 8;
    Buffer buf = vk.createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    VkCommandBuffer cmd = vk.beginOneShot();
    VkContext::imageBarrier(cmd, img.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_ACCESS_TRANSFER_READ_BIT);
    VkBufferImageCopy r{};
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.imageExtent = {img.width, img.height, 1};
    vkCmdCopyImageToBuffer(cmd, img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf.buffer, 1, &r);
    VkContext::imageBarrier(cmd, img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    vk.endOneShot(cmd);
    const uint16_t* px = static_cast<const uint16_t*>(buf.mapped);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        vk.destroyBuffer(buf);
        return false;
    }
    std::fprintf(f, "P6\n%u %u\n255\n", img.width, img.height);
    std::vector<uint8_t> row(size_t(img.width) * 3);
    for (uint32_t y = 0; y < img.height; ++y) {
        for (uint32_t x = 0; x < img.width; ++x)
            for (int c = 0; c < 3; ++c) {
                float v = halfToFloat(px[(size_t(y) * img.width + x) * 4 + size_t(c)]);
                row[size_t(x) * 3 + size_t(c)] = uint8_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
            }
        std::fwrite(row.data(), 1, row.size(), f);
    }
    std::fclose(f);
    vk.destroyBuffer(buf);
    return true;
}
