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
    marks.resize(size_t(n));
    textures.resize(m.textures);
    for (auto it = pngIndex.begin(); it != pngIndex.end();) it = size_t(it->second) >= m.textures ? pngIndex.erase(it) : std::next(it);
    allNormals.resize(m.triangles * 3);
    allTangents.resize(m.triangles * 3);
    allUVs.resize(m.triangles * 6);
    allTriLod.resize(m.triangles);
    allTriMat.resize(m.triangles);
    allMaterials.resize(m.materials * kMaterialFloats);
    names.resize(m.materials);
    for (auto* v : {&allNormals, &allTangents}) v->shrink_to_fit(); // también en la RAM
    for (auto* v : {&allUVs, &allTriLod}) v->shrink_to_fit();
    upload();
}

void MeshLibrary::destroy() {
    if (!vk) return;
    for (MeshGPU& g : meshes) destroyMesh(*vk, g);
    meshes.clear();
    marks.clear();
    for (Buffer* b : {&cornerNormalBuf, &cornerUVBuf, &triInfoBuf, &materialBuf, &cornerTangentBuf})
        vk->destroyBuffer(*b);
    for (Texture& t : textures) destroyTexture(t);
    textures.clear();
    pngIndex.clear();
    vkDestroySampler(vk->device, sampler, nullptr);
    vk = nullptr;
}

void MeshLibrary::writeDescriptors(VkDescriptorSet set) const {
    const VkDescriptorBufferInfo bi[5] = {{cornerNormalBuf.buffer, 0, VK_WHOLE_SIZE},
                                          {cornerUVBuf.buffer, 0, VK_WHOLE_SIZE},
                                          {triInfoBuf.buffer, 0, VK_WHOLE_SIZE},
                                          {materialBuf.buffer, 0, VK_WHOLE_SIZE},
                                          {cornerTangentBuf.buffer, 0, VK_WHOLE_SIZE}};
    // Los huecos del array de texturas sin usar apuntan a la blanca.
    std::vector<VkDescriptorImageInfo> ii(kMaxTextures);
    for (uint32_t i = 0; i < kMaxTextures; ++i)
        ii[i] = {sampler, textures[i < textures.size() ? i : 0].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wr[6]{};
    for (int i = 0; i < 6; ++i) {
        wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wr[i].dstSet = set;
        wr[i].dstBinding = uint32_t(6 + i);
        wr[i].descriptorCount = 1;
        wr[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    }
    for (int i = 0; i < 4; ++i) wr[i].pBufferInfo = &bi[i];
    wr[4].descriptorCount = kMaxTextures;
    wr[4].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wr[4].pImageInfo = ii.data();
    wr[5].pBufferInfo = &bi[4];
    vkUpdateDescriptorSets(vk->device, 6, wr, 0, nullptr);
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

int MeshLibrary::add(const Mesh& mesh, std::string& error, const Mesh* shared, int sharedMesh) {
    vkDeviceWaitIdle(vk->device);
    MeshGPU g;
    marks.push_back({allTriMat.size(), allMaterials.size() / kMaterialFloats, textures.size()});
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
    std::vector<uint32_t> order;
    uint32_t partCount[3];
    for (int p = 0; p < 3; ++p) {
        const size_t before = order.size();
        for (uint32_t t = 0; t < TM0.size(); ++t)
            if (part(TM0[t]) == p) order.push_back(t);
        partCount[p] = uint32_t(order.size() - before);
    }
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
    g.firstTriangle = uint32_t(allTriMat.size());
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
    // Por esquina: normal y UV. Por triángulo: material, y cuánto mide su textura respecto a
    // su superficie (para elegir el nivel de mip; ver el shader).
    allNormals.reserve(allNormals.size() + N.size());
    allTangents.reserve(allTangents.size() + N.size());
    for (size_t c = 0; c < N.size(); ++c) {
        allNormals.push_back(packDirection(N[c], false));
        allTangents.push_back(packDirection(Vec3(TG[4 * c], TG[4 * c + 1], TG[4 * c + 2]), TG[4 * c + 3] < 0));
    }
    allUVs.insert(allUVs.end(), UV.begin(), UV.end());
    for (size_t t = 0; t < TM.size(); ++t) {
        allTriMat.push_back(TM[t] >= 0 ? firstMat + TM[t] : -1);
        const Vec3 &a = P[I[3 * t]], &b = P[I[3 * t + 1]], &c = P[I[3 * t + 2]];
        const float area = 0.5f * length(cross(b - a, c - a));
        const float* u = &UV[6 * t];
        const float uvArea = 0.5f * std::fabs((u[2] - u[0]) * (u[5] - u[1]) - (u[4] - u[0]) * (u[3] - u[1]));
        allTriLod.push_back(area > 0 && uvArea > 0 ? 0.5f * std::log2(uvArea / area) : -20.0f);
    }
    meshes.push_back(g);
    if (!batch) upload();
    return int(meshes.size()) - 1;
}

void MeshLibrary::materialsChanged() {
    vkDeviceWaitIdle(vk->device);
    vk->upload(materialBuf, allMaterials.data(), allMaterials.size() * 4);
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
    upload();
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
