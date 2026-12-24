#include "mesh_library.h"
#include "gpu_types.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string_view>
#include <thread>

void MeshLibrary::init(VkContext& ctx) {
    vk = &ctx;
    // Muestreador de las texturas: bilineal entre texels y lineal entre niveles de mip
    // (trilineal), repitiendo la textura fuera de [0, 1].
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.maxLod = VK_LOD_CLAMP_NONE;
    sci.anisotropyEnable = VK_TRUE; // sólo cuenta con textureGrad (sampleGrazing en el shader)
    sci.maxAnisotropy = 8.0f;
    VK_CHECK(vkCreateSampler(vk->device, &sci, nullptr, &sampler));
    addTexture(RgbaImage{1, 1, {255, 255, 255, 255}}, true);
    upload(); // buffers vacíos: el set ya es válido aunque no haya ninguna malla
}

void MeshLibrary::destroyMesh(VkContext& vk, MeshGPU& g) {
    for (AccelStruct* a : {&g.blas, &g.glassBlas, &g.cutoutBlas}) destroyAccel(vk, *a);
}

void MeshLibrary::destroyTexture(Texture& t) {
    vkDestroyImageView(vk->device, t.view, nullptr);
    vkDestroyImage(vk->device, t.image, nullptr);
    vkFreeMemory(vk->device, t.memory, nullptr);
}

void MeshLibrary::keepFirst(int n) {
    if (n >= count()) return;
    vkDeviceWaitIdle(vk->device);
    const Mark m = marks[size_t(n)];
    for (size_t i = size_t(n); i < meshes.size(); ++i) destroyMesh(*vk, meshes[i]);
    for (size_t i = m.textures; i < textures.size(); ++i) destroyTexture(textures[i]);
    meshes.resize(size_t(n));
    meshNames.resize(size_t(n));
    for (auto it = byName.begin(); it != byName.end();) it = it->second >= n ? byName.erase(it) : std::next(it);
    marks.resize(size_t(n));
    textures.resize(m.textures);
    for (auto it = pngIndex.begin(); it != pngIndex.end();) it = size_t(it->second) >= m.textures ? pngIndex.erase(it) : std::next(it);
    triangles.resize(m.triangles);
    triangles.shrink_to_fit(); // también en la RAM
    allMaterials.resize(m.materials * kMaterialFloats);
    names.resize(m.materials);
    upload();
}

void MeshLibrary::destroy() {
    if (!vk) return;
    for (MeshGPU& g : meshes) destroyMesh(*vk, g);
    meshes.clear();
    marks.clear();
    for (Buffer* b : {&triangleBuf, &materialBuf})
        vk->destroyBuffer(*b);
    for (Texture& t : textures) destroyTexture(t);
    textures.clear();
    pngIndex.clear();
    vkDestroySampler(vk->device, sampler, nullptr);
    vk = nullptr;
}

void MeshLibrary::writeDescriptors(VkDescriptorSet set) const {
    const VkDescriptorBufferInfo bi[2] = {{triangleBuf.buffer, 0, VK_WHOLE_SIZE}, {materialBuf.buffer, 0, VK_WHOLE_SIZE}};
    // Los huecos del array de texturas sin usar apuntan a la blanca.
    std::vector<VkDescriptorImageInfo> ii(kMaxTextures);
    for (uint32_t i = 0; i < kMaxTextures; ++i)
        ii[i] = {sampler, textures[i < textures.size() ? i : 0].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wr[3]{};
    for (uint32_t i = 0; i < 3; ++i) {
        wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wr[i].dstSet = set;
        wr[i].dstBinding = i == 0 ? 6 : 8 + i; // 6, 9 y 10
        wr[i].descriptorCount = i == 2 ? kMaxTextures : 1;
        wr[i].descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        if (i == 2) wr[i].pImageInfo = ii.data();
        else wr[i].pBufferInfo = &bi[i];
    }
    vkUpdateDescriptorSets(vk->device, 3, wr, 0, nullptr);
}

// Una dirección en 32 bits; ver unpackDirection en rt/bindings.glsl.
static uint32_t packDirection(const Vec3& d, bool negative) {
    const float l = std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z);
    Vec3 n = l > 1e-12f ? d / l : Vec3(0, 1, 0);
    if (n.z < 0) {
        const float x = (1 - std::fabs(n.y)) * (n.x >= 0 ? 1.0f : -1.0f), y = (1 - std::fabs(n.x)) * (n.y >= 0 ? 1.0f : -1.0f);
        n.x = x;
        n.y = y;
    }
    const uint32_t a = uint32_t(std::lround((n.x * 0.5f + 0.5f) * 65535.0f)), b = uint32_t(std::lround((n.y * 0.5f + 0.5f) * 32767.0f));
    return a | (negative ? 0x10000u : 0u) | (b << 17);
}

bool MeshLibrary::fits(size_t count, std::string& error) const {
    // Por triángulo: sus datos, sus vértices y su BLAS (con la copia para subirlos). Más lo que ocupan sus texturas, ya preparadas, y
    // un margen.
    const double need = double(count) * 190.0 + double(preparedBytes()) + 150e6;
    const double have = double(vk->freeVideoMemory());
    if (need < have) return true;
    char text[160];
    std::snprintf(text, sizeof text, "no cabe en la tarjeta: necesita unos %.1f GB y quedan %.1f GB libres", need / 1e9, have / 1e9);
    error = text;
    return false;
}

int MeshLibrary::add(const Mesh& mesh, std::string& error, const std::string& name, const Mesh* shared, int sharedMesh) {
    vkDeviceWaitIdle(vk->device);
    MeshGPU g;
    marks.push_back({triangles.size(), allMaterials.size() / kMaterialFloats, textures.size()});
    // Posiciones e índices: sólo para construir el BLAS (el hardware los recorre solo).
    const auto& P = mesh.positions();
    // Reordenar los triángulos: primero los opacos, luego los recortados por alfa y al final los
    // de cristal, con todos sus datos por esquina y por triángulo.
    const auto& mats = shared ? shared->materials() : mesh.materials();
    auto part = [&](int m) {
        if (m < 0) return 0;
        const Mesh::Material& mt = mats[size_t(m)];
        return mt.transmission > 0.0f ? 2 : mt.alphaTest ? 1 : 0;
    };
    const auto& TM0 = mesh.triangleMaterials();
    std::vector<const AlphaLevels*> alpha(mats.size(), nullptr);
    for (size_t m = 0; m < mats.size(); ++m)
        if (part(int(m)) == 1 && !mats[m].decal) alpha[m] = alphaOf(mats[m]);
    std::vector<uint8_t> where(TM0.size()); // 0 macizo, 1 recortado, 2 cristal, 3 a la basura
#pragma omp parallel for schedule(static) if (TM0.size() > 20000)
    for (size_t t = 0; t < TM0.size(); ++t) {
        where[t] = uint8_t(part(TM0[t]));
        const AlphaLevels* a = TM0[t] >= 0 ? alpha[size_t(TM0[t])] : nullptr;
        if (!a) continue;
        const float *b = mats[size_t(TM0[t])].baseUV, *in = &mesh.cornerUVs()[6 * t];
        float uv[6];
        for (size_t c = 0; c < 3; ++c) {
            uv[2 * c] = b[0] * in[2 * c] + b[1] * in[2 * c + 1] + b[2];
            uv[2 * c + 1] = b[3] * in[2 * c] + b[4] * in[2 * c + 1] + b[5];
        }
        const AlphaBits::State s = triangleOpacity(uv, *a);
        if (s != AlphaBits::Unknown) where[t] = s == AlphaBits::Solid ? 0 : 3;
    }
    // Si la malla es toda de hojas y sólo algunas son macizas, se quedan con las demás: separarlas daría dos estructuras una encima de
    // otra, y todos los rayos tendrían que mirar las dos.
    size_t solid = 0, asked = 0;
    for (size_t t = 0; t < where.size(); ++t) {
        solid += where[t] == 0 && part(TM0[t]) == 0;
        asked += where[t] == 1;
    }
    if (!solid && asked)
        for (size_t t = 0; t < where.size(); ++t)
            if (where[t] == 0) where[t] = 1;
    // Repartirlos contando primero cuántos hay de cada uno: una sola pasada, y en su orden.
    uint32_t partCount[4] = {};
    for (uint8_t w : where) ++partCount[w];
    std::vector<uint32_t> order(partCount[0] + partCount[1] + partCount[2]);
    uint32_t next[4] = {0, partCount[0], partCount[0] + partCount[1], 0};
    for (uint32_t t = 0; t < where.size(); ++t)
        if (where[t] < 3) order[next[where[t]]++] = t;
    std::vector<uint32_t> I(order.size() * 3);
    for (size_t k = 0; k < order.size(); ++k)
        for (size_t c = 0; c < 3; ++c) I[3 * k + c] = mesh.indices()[3 * size_t(order[k]) + c];
    std::vector<float> pos(P.size() * 3);
    for (size_t i = 0; i < P.size(); ++i) {
        pos[3 * i] = P[i].x; pos[3 * i + 1] = P[i].y; pos[3 * i + 2] = P[i].z;
    }
    const VkBufferUsageFlags asInput =
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    // (Sólo hacen falta para construir el BLAS, que se queda con su propia copia.)
    Buffer vertices = vk->createBuffer(pos.size() * 4, asInput, false);
    vk->upload(vertices, pos.data(), pos.size() * 4);
    uint32_t partFirst = 0;
    AccelStruct* blases[3] = {&g.blas, &g.cutoutBlas, &g.glassBlas};
    for (int p = 0; p < 3; ++p) {
        if (partCount[p]) {
            Buffer indices = vk->createBuffer(size_t(partCount[p]) * 12, asInput, false);
            vk->upload(indices, I.data() + size_t(partFirst) * 3, size_t(partCount[p]) * 12);
            *blases[p] = buildBlasTriangles(*vk, vertices, uint32_t(P.size()), indices, partCount[p], p != 1);
            vk->destroyBuffer(indices);
        }
        partFirst += partCount[p];
    }
    vk->destroyBuffer(vertices);
    g.bmin = mesh.boundsMin();
    g.bmax = mesh.boundsMax();
    g.firstTriangle = uint32_t(triangles.size());
    g.firstCutoutTriangle = g.firstTriangle + partCount[0];
    g.firstGlassTriangle = g.firstCutoutTriangle + partCount[1];

    // Materiales: sus texturas pasan a ser números en el array de texturas.
    const int firstMat = shared ? firstMaterial(sharedMesh) : int(allMaterials.size() / kMaterialFloats);
    for (const Mesh::Material& m : mesh.materials()) {
        int color = -1;
        if (!m.textureData.empty()) {
            color = addPng(m.textureData, true, m.name, error);
        } else if (!m.texture.empty()) {
            RgbaImage img;
            std::string e;
            if (loadTga(m.texture, img, e)) color = addTexture(img, true);
            else error += m.name + ": " + e + "\n"; // sin textura: se queda con su color difuso
        }
        const int normalMap = m.normalScale != 0.0f ? addPng(m.normalTextureData, false, m.name + " (normales)", error) : -1;
        const int rough = addPng(m.roughTextureData, false, m.name + " (rugosidad)", error);
        const int emissive = addPng(m.emissiveTextureData, true, m.name + " (emisión)", error);
        // Emisor: ilumina como luz de área (está en la lista de emisores de la escena), así que
        // los rayos de luz indirecta no lo cuentan otra vez. Mismo criterio que export_blend.py.
        // El paisaje, igual: su luz entra por los paneles de las ventanas.
        const bool emitter = m.backdrop || (m.pbr && emissive < 0 && std::max({m.emission.x, m.emission.y, m.emission.z}) >= 1.0f);
        const float* bu = m.baseUV;
        const float* nu = m.normalUV;
        const float mat[kMaterialFloats] = {m.kd.x, m.kd.y, m.kd.z, float(color),
                                            m.reflectivity, float(normalMap), m.normalScale, m.clearcoat ? 1.0f : 0.0f,
                                            m.emission.x, m.emission.y, m.emission.z, m.transmission > 0 ? 1.0f : 0.0f,
                                            bu[0], bu[1], bu[2], float(m.kind),
                                            bu[3], bu[4], bu[5], m.param,
                                            nu[0], nu[1], nu[2], 0,
                                            nu[3], nu[4], nu[5], 0,
                                            m.roughness, m.metallic, float(rough), float(emissive),
                                            emitter ? 1.0f : 0.0f, (m.alphaTest ? 1.0f : 0.0f) + (m.leaf ? 2.0f : 0.0f), m.specular, m.decal ? 1.0f : 0.0f};
        allMaterials.insert(allMaterials.end(), mat, mat + kMaterialFloats);
        names.push_back(m.name.empty() ? "(sin nombre)" : m.name);
    }
    // Los triángulos: sus esquinas, su material y cuánto mide su textura respecto a su superficie (para elegir el nivel de mip; ver
    // el shader). Cada uno sale sólo de los datos de la malla, así que se reparten entre los hilos.
    const size_t base = triangles.size();
    triangles.resize(base + order.size());
#pragma omp parallel for schedule(static) if (order.size() > 20000)
    for (size_t k = 0; k < order.size(); ++k) {
        const size_t t = order[k];
        TriangleGPU& o = triangles[base + k];
        const Vec3* n = &mesh.cornerNormals()[3 * t];
        const float *tg = &mesh.cornerTangents()[12 * t], *u = &mesh.cornerUVs()[6 * t];
        for (size_t c = 0; c < 3; ++c) {
            o.normal[c] = packDirection(n[c], false);
            o.tangent[c] = packDirection(Vec3(tg[4 * c], tg[4 * c + 1], tg[4 * c + 2]), tg[4 * c + 3] < 0);
            o.uv[c][0] = u[2 * c];
            o.uv[c][1] = u[2 * c + 1];
        }
        o.material = TM0[t] >= 0 ? firstMat + TM0[t] : -1;
        const Vec3 &a = P[I[3 * k]], &b = P[I[3 * k + 1]], &c = P[I[3 * k + 2]];
        const float area = 0.5f * length(cross(b - a, c - a)), uvArea = 0.5f * std::fabs((u[2] - u[0]) * (u[5] - u[1]) - (u[4] - u[0]) * (u[3] - u[1]));
        o.lodBase = area > 0 && uvArea > 0 ? 0.5f * std::log2(uvArea / area) : -20.0f;
    }
    meshes.push_back(g);
    meshNames.push_back(name);
    if (!name.empty()) byName[name] = int(meshes.size()) - 1;
    if (!batch) upload();
    return int(meshes.size()) - 1;
}

void MeshLibrary::materialsChanged() {
    vkDeviceWaitIdle(vk->device);
    vk->upload(materialBuf, allMaterials.data(), allMaterials.size() * 4);
}

void MeshLibrary::upload() {
    vkDeviceWaitIdle(vk->device);
    ++changes;
    for (Buffer* b : {&triangleBuf, &materialBuf})
        vk->destroyBuffer(*b);
    auto make = [&](Buffer& buf, const void* data, size_t bytes) {
        buf = vk->createBuffer(std::max<size_t>(bytes, 16),
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
        if (bytes) vk->upload(buf, data, bytes);
    };
    make(triangleBuf, triangles.data(), triangles.size() * sizeof(TriangleGPU));
    make(materialBuf, allMaterials.data(), allMaterials.size() * 4);
}

MeshLibrary::TextureKey MeshLibrary::keyOf(const std::vector<uint8_t>& file, bool srgb) {
    return {std::hash<std::string_view>{}({reinterpret_cast<const char*>(file.data()), file.size()}), srgb};
}

void MeshLibrary::decodeTextures(const std::vector<const Mesh*>& list0, std::atomic<int>& done, std::atomic<int>& total) {
    std::map<TextureKey, const std::vector<uint8_t>*> todo;
    for (const Mesh* mesh : list0)
    for (const Mesh::Material& m : mesh->materials()) {
        for (const auto* t : {&m.textureData, &m.emissiveTextureData})
            if (!t->empty()) todo.emplace(keyOf(*t, true), t);
        for (const auto* t : {&m.normalTextureData, &m.roughTextureData})
            if (!t->empty()) todo.emplace(keyOf(*t, false), t);
    }
    std::vector<std::pair<TextureKey, const std::vector<uint8_t>*>> list(todo.begin(), todo.end());
    std::vector<Bc7Texture> images(list.size());
    total += int(list.size());
    std::atomic<size_t> next{0};
    std::vector<std::thread> pool;
    const unsigned n = std::clamp(std::thread::hardware_concurrency(), 2u, 12u);
    for (unsigned k = 0; k < n; ++k)
        pool.emplace_back([&] {
            for (size_t i; (i = next++) < list.size(); ++done) {
                const TextureKey& k = list[i].first;
                char name[48];
                std::snprintf(name, sizeof name, "%016zx_%zx%s", k.first, list[i].second->size(), k.second ? "s" : "");
                if (loadBc7Cache(name, images[i])) continue;
                std::string e;
                RgbaImage img;
                if (!decodePng(list[i].second->data(), list[i].second->size(), img, e)) continue; // add() dirá el error
                images[i] = compressBc7(img, k.second);
                saveBc7Cache(name, images[i]);
            }
        });
    for (std::thread& t : pool) t.join();
    for (size_t i = 0; i < list.size(); ++i)
        if (!images[i].data.empty()) decoded.emplace(list[i].first, std::move(images[i]));
}

void MeshLibrary::endBatch() {
    batch = false;
    decoded.clear();
    alphas.clear();
    upload();
}

// Se llama antes de subir la textura, mientras aún está en la memoria.
const AlphaLevels* MeshLibrary::alphaOf(const Mesh::Material& m) {
    if (m.textureData.empty()) return nullptr;
    const TextureKey key = keyOf(m.textureData, true);
    if (auto it = alphas.find(key); it != alphas.end()) return &it->second;
    if (auto it = decoded.find(key); it != decoded.end()) return &alphas.emplace(key, AlphaLevels(it->second)).first->second;
    RgbaImage img;
    std::string e;
    if (!decodePng(m.textureData.data(), m.textureData.size(), img, e)) return nullptr;
    return &alphas.emplace(key, AlphaLevels(img)).first->second;
}

int MeshLibrary::addPng(const std::vector<uint8_t>& png, bool srgb, const std::string& what, std::string& error) {
    if (png.empty()) return -1;
    const TextureKey key = keyOf(png, srgb);
    if (auto it = pngIndex.find(key); it != pngIndex.end()) return it->second;
    if (onProgress) onProgress();
    RgbaImage img;
    std::string e;
    if (auto it = decoded.find(key); it != decoded.end()) {
        const int n = addTexture(it->second, srgb);
        decoded.erase(it);
        return pngIndex[key] = n;
    }
    if (!decodePng(png.data(), png.size(), img, e)) {
        error += what + ": " + e + "\n";
        return -1;
    }
    return pngIndex[key] = addTexture(img, srgb);
}

void MeshLibrary::allocateTexture(Texture& out, uint32_t W, uint32_t H, uint32_t mips, VkFormat format) {
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = format;
    ci.extent = {W, H, 1};
    ci.mipLevels = mips;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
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
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = ci.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1};
    VK_CHECK(vkCreateImageView(vk->device, &vi, nullptr, &out.view));
}

size_t MeshLibrary::preparedBytes() const {
    size_t n = 0;
    for (const auto& d : decoded) n += d.second.data.size();
    return n;
}

int MeshLibrary::addTexture(const Bc7Texture& t, bool srgb) {
    if (textures.size() >= kMaxTextures) return 0; // no cabe: blanca
    Texture out;
    allocateTexture(out, t.width, t.height, t.mips, srgb ? VK_FORMAT_BC7_SRGB_BLOCK : VK_FORMAT_BC7_UNORM_BLOCK);
    Buffer staging = vk->createBuffer(t.data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
    std::memcpy(staging.mapped, t.data.data(), t.data.size());
    std::vector<VkBufferImageCopy> regions(t.mips);
    VkDeviceSize at = 0;
    for (uint32_t m = 0; m < t.mips; ++m) {
        const uint32_t w = std::max(1u, t.width >> m), h = std::max(1u, t.height >> m);
        regions[m].bufferOffset = at;
        regions[m].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
        regions[m].imageExtent = {w, h, 1};
        at += Bc7Texture::levelBytes(w, h);
    }
    VkCommandBuffer cmd = vk->beginOneShot();
    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ib.image = out.image;
    ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, t.mips, 0, 1};
    ib.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    ib.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &ib);
    vkCmdCopyBufferToImage(cmd, staging.buffer, out.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, t.mips, regions.data());
    ib.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    ib.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    ib.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    ib.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &ib);
    vk->endOneShot(cmd);
    vk->destroyBuffer(staging);
    textures.push_back(out);
    return int(textures.size()) - 1;
}

// Cada textura es una imagen aparte, con su tamaño. (Antes iban todas como capas de una sola
// imagen, reescaladas a la mayor: con un suelo de 4096x4096 habrían ocupado varios GB.) El
// shader las ve como un array de descriptores y elige con un número.
int MeshLibrary::addTexture(const RgbaImage& img, bool srgb) {
    if (textures.size() >= kMaxTextures) return 0; // no cabe: blanca
    const uint32_t W = img.width, H = img.height;
    uint32_t mips = 1;
    while ((std::max(W, H) >> mips) > 0) ++mips;

    Texture out;
    allocateTexture(out, W, H, mips, srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM);

    // Nivel 0 desde un buffer visible por la CPU; cada nivel siguiente, reduciendo el anterior a
    // la mitad en la GPU (que en las texturas sRGB promedia en lineal, como debe ser).
    Buffer staging = vk->createBuffer(img.pixels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
    std::memcpy(staging.mapped, img.pixels.data(), img.pixels.size());
    VkCommandBuffer cmd = vk->beginOneShot();
    auto barrier = [&](uint32_t mip, uint32_t count, VkImageLayout from, VkImageLayout to, VkAccessFlags src,
                       VkAccessFlags dst) {
        VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        ib.image = out.image;
        ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mip, count, 0, 1};
        ib.oldLayout = from;
        ib.newLayout = to;
        ib.srcAccessMask = src;
        ib.dstAccessMask = dst;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &ib);
    };
    barrier(0, mips, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy r{};
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.imageExtent = {W, H, 1};
    vkCmdCopyBufferToImage(cmd, staging.buffer, out.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    auto extent = [&](uint32_t m) {
        return VkOffset3D{int32_t(std::max(1u, W >> m)), int32_t(std::max(1u, H >> m)), 1};
    };
    for (uint32_t m = 1; m < mips; ++m) {
        barrier(m - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        VkImageBlit b{};
        b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 0, 1};
        b.srcOffsets[1] = extent(m - 1);
        b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
        b.dstOffsets[1] = extent(m);
        vkCmdBlitImage(cmd, out.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, out.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR);
    }
    if (mips > 1)
        barrier(0, mips - 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT);
    barrier(mips - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    vk->endOneShot(cmd);
    vk->destroyBuffer(staging);
    textures.push_back(out);
    return int(textures.size()) - 1;
}
