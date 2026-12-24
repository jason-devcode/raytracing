#include "image_io.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include <png.h>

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

// Copia una imagen RGBA16F (en layout GENERAL) a la CPU, en RGB de 8 bits. Espera a que la GPU termine.
static std::vector<uint8_t> readPixels(VkContext& vk, const Image& img) {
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
    std::vector<uint8_t> rgb(size_t(img.width) * img.height * 3);
    for (size_t i = 0; i < size_t(img.width) * img.height; ++i)
        for (size_t c = 0; c < 3; ++c)
            rgb[3 * i + c] = uint8_t(std::lround(std::clamp(halfToFloat(px[4 * i + c]), 0.0f, 1.0f) * 255.0f));
    vk.destroyBuffer(buf);
    return rgb;
}

bool saveImagePpm(VkContext& vk, const Image& img, const std::string& path) {
    const std::vector<uint8_t> rgb = readPixels(vk, img);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "P6\n%u %u\n255\n", img.width, img.height);
    const bool ok = std::fwrite(rgb.data(), 1, rgb.size(), f) == rgb.size();
    std::fclose(f);
    return ok;
}

bool saveImagePng(VkContext& vk, const Image& img, const std::string& path) {
    const std::vector<uint8_t> rgb = readPixels(vk, img);
    png_image png{};
    png.version = PNG_IMAGE_VERSION;
    png.width = img.width;
    png.height = img.height;
    png.format = PNG_FORMAT_RGB;
    return png_image_write_to_file(&png, path.c_str(), 0, rgb.data(), 0, nullptr) != 0;
}
