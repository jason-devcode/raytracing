#include "mesh_library.h"
#include "gpu_types.h"

#include <algorithm>
#include <cmath>
#include <cstring>

void MeshLibrary::init(VkContext& ctx) {
    vk = &ctx;
    // Muestreador de las texturas: bilineal entre texels y lineal entre niveles de mip
    // (trilineal), repitiendo la textura fuera de [0, 1].
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.maxLod = VK_LOD_CLAMP_NONE;
    VK_CHECK(vkCreateSampler(vk->device, &sci, nullptr, &sampler));
    upload(); // buffers vacíos: el set ya es válido aunque no haya ninguna malla
}

void MeshLibrary::destroy() {
    if (!vk) return;
    for (MeshGPU& g : meshes) {
        destroyAccel(*vk, g.blas);
        destroyAccel(*vk, g.glassBlas);
        vk->destroyBuffer(g.vertices);
        vk->destroyBuffer(g.indices);
        vk->destroyBuffer(g.glassIndices);
    }
    meshes.clear();
    for (Buffer* b : {&cornerNormalBuf, &cornerUVBuf, &triInfoBuf, &materialBuf, &cornerTangentBuf})
        vk->destroyBuffer(*b);
    destroyTextureArray(colorTex);
    destroyTextureArray(normalTex);
    vkDestroySampler(vk->device, sampler, nullptr);
    vk = nullptr;
}

void MeshLibrary::writeDescriptors(VkDescriptorSet set) const {
    {
        VkDescriptorBufferInfo bi[4] = {{cornerNormalBuf.buffer, 0, VK_WHOLE_SIZE},
                                        {cornerUVBuf.buffer, 0, VK_WHOLE_SIZE},
                                        {triInfoBuf.buffer, 0, VK_WHOLE_SIZE},
                                        {materialBuf.buffer, 0, VK_WHOLE_SIZE}};
        VkDescriptorBufferInfo ti{cornerTangentBuf.buffer, 0, VK_WHOLE_SIZE};
        VkDescriptorImageInfo ii[2] = {{sampler, colorTex.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {sampler, normalTex.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        // Bindings 6..12: normales, UVs, info de triángulos, materiales, texturas de color,
        // tangentes, mapas de normales.
        VkWriteDescriptorSet wr[7]{};
        for (int i = 0; i < 7; ++i) {
            wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[i].dstSet = set;
            wr[i].dstBinding = uint32_t(6 + i);
            wr[i].descriptorCount = 1;
            const bool image = i == 4 || i == 6;
            wr[i].descriptorType = image ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        }
        for (int i = 0; i < 4; ++i) wr[i].pBufferInfo = &bi[i];
        wr[4].pImageInfo = &ii[0];
        wr[5].pBufferInfo = &ti;
        wr[6].pImageInfo = &ii[1];
        vkUpdateDescriptorSets(vk->device, 7, wr, 0, nullptr);
    }
}

int MeshLibrary::add(const Mesh& mesh, std::string& error) {
    vkDeviceWaitIdle(vk->device);
    MeshGPU g;
    // Posiciones e índices: sólo para construir el BLAS (el hardware los recorre solo).
    const auto& P = mesh.positions();
    // Reordenar los triángulos: primero los opacos y al final los de cristal, con todos sus
    // datos por esquina y por triángulo.
    const auto& mats = mesh.materials();
    auto isGlass = [&](int m) { return m >= 0 && mats[size_t(m)].transmission > 0.0f; };
    const auto& TM0 = mesh.triangleMaterials();
    std::vector<uint32_t> order;
    for (int pass = 0; pass < 2; ++pass)
        for (uint32_t t = 0; t < TM0.size(); ++t)
            if (isGlass(TM0[t]) == (pass == 1)) order.push_back(t);
    uint32_t solidCount = 0;
    while (solidCount < order.size() && !isGlass(TM0[order[solidCount]])) ++solidCount;
    std::vector<uint32_t> I(order.size() * 3);
    std::vector<Vec3> N(order.size() * 3);
    std::vector<float> UV(order.size() * 6), TG(order.size() * 12);
    std::vector<int> TM(order.size());
    for (size_t k = 0; k < order.size(); ++k) {
        const size_t t = order[k];
        TM[k] = TM0[t];
        for (size_t c = 0; c < 3; ++c) {
            I[3 * k + c] = mesh.indices()[3 * t + c];
            N[3 * k + c] = mesh.cornerNormals()[3 * t + c];
            for (size_t j = 0; j < 2; ++j) UV[6 * k + 2 * c + j] = mesh.cornerUVs()[6 * t + 2 * c + j];
            for (size_t j = 0; j < 4; ++j) TG[12 * k + 4 * c + j] = mesh.cornerTangents()[12 * t + 4 * c + j];
        }
    }
    std::vector<float> pos(P.size() * 3);
    for (size_t i = 0; i < P.size(); ++i) {
        pos[3 * i] = P[i].x; pos[3 * i + 1] = P[i].y; pos[3 * i + 2] = P[i].z;
    }
    const VkBufferUsageFlags asInput =
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    g.vertices = vk->createBuffer(pos.size() * 4, asInput, false);
    vk->upload(g.vertices, pos.data(), pos.size() * 4);
    const uint32_t glassCount = uint32_t(order.size()) - solidCount;
    if (solidCount) {
        g.indices = vk->createBuffer(size_t(solidCount) * 12, asInput, false);
        vk->upload(g.indices, I.data(), size_t(solidCount) * 12);
        g.blas = buildBlasTriangles(*vk, g.vertices, uint32_t(P.size()), g.indices, solidCount);
    }
    if (glassCount) {
        g.glassIndices = vk->createBuffer(size_t(glassCount) * 12, asInput, false);
        vk->upload(g.glassIndices, I.data() + size_t(solidCount) * 3, size_t(glassCount) * 12);
        g.glassBlas = buildBlasTriangles(*vk, g.vertices, uint32_t(P.size()), g.glassIndices, glassCount);
    }
    g.bmin = mesh.boundsMin();
    g.bmax = mesh.boundsMax();
    g.firstTriangle = uint32_t(allTriMat.size());
    g.firstGlassTriangle = g.firstTriangle + solidCount;

    // Materiales: sus texturas pasan a ser capas del array de texturas.
    const int firstMat = int(allMaterials.size() / kMaterialFloats);
    for (const Mesh::Material& m : mesh.materials()) {
        float layer = -1.0f;
        if (!m.texture.empty() || !m.textureData.empty()) {
            RgbaImage img;
            std::string e;
            const bool ok = m.textureData.empty() ? loadTga(m.texture, img, e)
                                                  : decodePng(m.textureData.data(), m.textureData.size(), img, e);
            if (ok) {
                layer = float(textures.size());
                textures.push_back(std::move(img));
            } else {
                error += m.name + ": " + e + "\n"; // sin textura: se queda con su color difuso
            }
        }
        float normalLayer = -1.0f;
        if (!m.normalTextureData.empty() && m.normalScale != 0.0f) {
            RgbaImage img;
            std::string e;
            if (decodePng(m.normalTextureData.data(), m.normalTextureData.size(), img, e)) {
                normalLayer = float(normalMaps.size());
                normalMaps.push_back(std::move(img));
            } else {
                error += m.name + " (normales): " + e + "\n";
            }
        }
        const float* bu = m.baseUV;
        const float* nu = m.normalUV;
        const float mat[kMaterialFloats] = {m.kd.x, m.kd.y, m.kd.z, layer,
                                            m.reflectivity, normalLayer, m.normalScale, m.clearcoat ? 1.0f : 0.0f,
                                            m.emission.x, m.emission.y, m.emission.z, m.transmission > 0 ? 1.0f : 0.0f,
                                            bu[0], bu[1], bu[2], 0,
                                            bu[3], bu[4], bu[5], 0,
                                            nu[0], nu[1], nu[2], 0,
                                            nu[3], nu[4], nu[5], 0};
        allMaterials.insert(allMaterials.end(), mat, mat + kMaterialFloats);
    }
    // Por esquina: normal y UV. Por triángulo: material, y cuánto mide su textura respecto a
    // su superficie (para elegir el nivel de mip; ver el shader).
    for (size_t c = 0; c < N.size(); ++c) {
        const float n[4] = {N[c].x, N[c].y, N[c].z, 0};
        allNormals.insert(allNormals.end(), n, n + 4);
    }
    allUVs.insert(allUVs.end(), UV.begin(), UV.end());
    allTangents.insert(allTangents.end(), TG.begin(), TG.end());
    for (size_t t = 0; t < TM.size(); ++t) {
        allTriMat.push_back(TM[t] >= 0 ? firstMat + TM[t] : -1);
        const Vec3 &a = P[I[3 * t]], &b = P[I[3 * t + 1]], &c = P[I[3 * t + 2]];
        const float area = 0.5f * length(cross(b - a, c - a));
        const float* u = &UV[6 * t];
        const float uvArea = 0.5f * std::fabs((u[2] - u[0]) * (u[5] - u[1]) - (u[4] - u[0]) * (u[3] - u[1]));
        allTriLod.push_back(area > 0 && uvArea > 0 ? 0.5f * std::log2(uvArea / area) : -20.0f);
    }
    meshes.push_back(g);
    upload();
    return int(meshes.size()) - 1;
}

void MeshLibrary::upload() {
    vkDeviceWaitIdle(vk->device);
    for (Buffer* b : {&cornerNormalBuf, &cornerUVBuf, &triInfoBuf, &materialBuf, &cornerTangentBuf})
        vk->destroyBuffer(*b);
    // Info por triángulo, intercalada: (material, base del mip).
    std::vector<uint32_t> tri(allTriMat.size() * 2);
    for (size_t t = 0; t < allTriMat.size(); ++t) {
        tri[2 * t] = uint32_t(allTriMat[t]);
        std::memcpy(&tri[2 * t + 1], &allTriLod[t], 4);
    }
    auto make = [&](Buffer& buf, const void* data, size_t bytes) {
        buf = vk->createBuffer(std::max<size_t>(bytes, 16),
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
        if (bytes) vk->upload(buf, data, bytes);
    };
    make(cornerNormalBuf, allNormals.data(), allNormals.size() * 4);
    make(cornerUVBuf, allUVs.data(), allUVs.size() * 4);
    make(triInfoBuf, tri.data(), tri.size() * 4);
    make(materialBuf, allMaterials.data(), allMaterials.size() * 4);
    make(cornerTangentBuf, allTangents.data(), allTangents.size() * 4);
    uploadTextureArray(textures, true, colorTex);
    uploadTextureArray(normalMaps, false, normalTex);
}

// sRGB <-> lineal, para hacer las medias de los mips en el espacio correcto (si se promedian
// los valores sRGB tal cual, los mips salen más oscuros de lo que deberían).
static float srgbToLinear(uint8_t c) {
    float x = c / 255.0f;
    return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
}
static uint8_t linearToSrgb(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    float y = x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f;
    return uint8_t(std::lround(y * 255.0f));
}

// Todas las texturas en una sola imagen con varias capas (un "array de texturas"): así el
// shader elige la textura con un número, sin tener que cambiar de descriptor. Todas las capas
// tienen que medir lo mismo, así que las más pequeñas se reescalan a la mayor. Cada capa lleva
// su cadena de mipmaps, calculada aquí en la CPU.
void MeshLibrary::destroyTextureArray(TexArray& t) {
    if (t.view) vkDestroyImageView(vk->device, t.view, nullptr);
    if (t.image) vkDestroyImage(vk->device, t.image, nullptr);
    if (t.memory) vkFreeMemory(vk->device, t.memory, nullptr);
    t = TexArray{};
}

void MeshLibrary::uploadTextureArray(const std::vector<RgbaImage>& textures, bool srgb, TexArray& out) {
    destroyTextureArray(out);
    // Sin texturas, una capa de 1x1: blanca (color) o "normal sin tocar" (0.5, 0.5, 1).
    const float empty[4] = {srgb ? 1.0f : 0.5f, srgb ? 1.0f : 0.5f, 1.0f, 1.0f};

    uint32_t W = 1, H = 1;
    for (const RgbaImage& t : textures) {
        W = std::max(W, t.width);
        H = std::max(H, t.height);
    }
    const uint32_t layers = std::max<uint32_t>(1, uint32_t(textures.size()));
    uint32_t mips = 1;
    while ((std::max(W, H) >> mips) > 0) ++mips;

    std::vector<uint8_t> data;
    std::vector<VkBufferImageCopy> regions;
    for (uint32_t l = 0; l < layers; ++l) {
        // Nivel 0, en lineal (si no hay texturas, una capa blanca de 1x1).
        std::vector<float> lin(size_t(W) * H * 4);
        for (size_t i = 0; i < size_t(W) * H; ++i)
            for (int c = 0; c < 4; ++c) lin[4 * i + c] = empty[c];
        if (l < textures.size()) {
            // Reescalar a W x H con interpolación bilineal, repitiendo la textura en los bordes
            // (casi todas se usan en mosaico).
            const RgbaImage& t = textures[l];
            auto texel = [&](int x, int y, int c) {
                x = ((x % int(t.width)) + int(t.width)) % int(t.width);
                y = ((y % int(t.height)) + int(t.height)) % int(t.height);
                uint8_t v = t.pixels[4 * (size_t(y) * t.width + size_t(x)) + size_t(c)];
                return (srgb && c < 3) ? srgbToLinear(v) : v / 255.0f;
            };
            for (uint32_t y = 0; y < H; ++y)
                for (uint32_t x = 0; x < W; ++x) {
                    const float fx = (x + 0.5f) * float(t.width) / float(W) - 0.5f;
                    const float fy = (y + 0.5f) * float(t.height) / float(H) - 0.5f;
                    const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
                    const float ax = fx - float(x0), ay = fy - float(y0);
                    float* q = &lin[4 * (size_t(y) * W + x)];
                    for (int c = 0; c < 4; ++c)
                        q[c] = (texel(x0, y0, c) * (1 - ax) + texel(x0 + 1, y0, c) * ax) * (1 - ay) +
                               (texel(x0, y0 + 1, c) * (1 - ax) + texel(x0 + 1, y0 + 1, c) * ax) * ay;
                }
        }
        uint32_t w = W, h = H;
        for (uint32_t m = 0; m < mips; ++m) {
            VkBufferImageCopy r{};
            r.bufferOffset = data.size();
            r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, l, 1};
            r.imageExtent = {w, h, 1};
            regions.push_back(r);
            for (size_t i = 0; i < size_t(w) * h; ++i) {
                for (int c = 0; c < 3; ++c)
                    data.push_back(srgb ? linearToSrgb(lin[4 * i + c])
                                        : uint8_t(std::lround(std::clamp(lin[4 * i + c], 0.0f, 1.0f) * 255.0f)));
                data.push_back(uint8_t(std::lround(std::clamp(lin[4 * i + 3], 0.0f, 1.0f) * 255.0f)));
            }
            // Siguiente nivel: media de cada bloque de 2x2.
            const uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
            std::vector<float> next(size_t(nw) * nh * 4, 0.0f);
            for (uint32_t y = 0; y < nh; ++y)
                for (uint32_t x = 0; x < nw; ++x)
                    for (uint32_t dy = 0; dy < 2; ++dy)
                        for (uint32_t dx = 0; dx < 2; ++dx) {
                            const uint32_t sx = std::min(w - 1, 2 * x + dx), sy = std::min(h - 1, 2 * y + dy);
                            for (int c = 0; c < 4; ++c)
                                next[4 * (size_t(y) * nw + x) + c] += 0.25f * lin[4 * (size_t(sy) * w + sx) + c];
                        }
            lin.swap(next);
            w = nw;
            h = nh;
        }
    }

    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    ci.extent = {W, H, 1};
    ci.mipLevels = mips;
    ci.arrayLayers = layers;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VK_CHECK(vkCreateImage(vk->device, &ci, nullptr, &out.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(vk->device, out.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = vk->findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK_CHECK(vkAllocateMemory(vk->device, &ai, nullptr, &out.memory));
    VK_CHECK(vkBindImageMemory(vk->device, out.image, out.memory, 0));
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = out.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vi.format = ci.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, layers};
    VK_CHECK(vkCreateImageView(vk->device, &vi, nullptr, &out.view));

    // Copiar desde un buffer intermedio visible por la CPU.
    Buffer staging = vk->createBuffer(data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
    std::memcpy(staging.mapped, data.data(), data.size());
    VkCommandBuffer cmd = vk->beginOneShot();
    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ib.image = out.image;
    ib.subresourceRange = vi.subresourceRange;
    ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ib.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    ib.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &ib);
    vkCmdCopyBufferToImage(cmd, staging.buffer, out.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           uint32_t(regions.size()), regions.data());
    ib.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    ib.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    ib.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    ib.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &ib);
    vk->endOneShot(cmd);
    vk->destroyBuffer(staging);
}
