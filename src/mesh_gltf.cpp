// Lector de glTF 2.0 (.gltf / .glb) para Mesh, con cgltf (third_party/cgltf, MIT).
//
// glTF describe una escena: nodos con transformaciones (en árbol) que apuntan a mallas, y
// cada malla son "primitivas" (trozos con un material). Aquí todo se aplana en una sola
// malla: cada triángulo, ya transformado al espacio de la escena, con su material.
//
// Los materiales de glTF son PBR (color base, metálico, rugosidad...). Nuestro raytracer
// sólo tiene color difuso + reflectividad + emisión, así que se traducen con una regla
// sencilla (ver translateMaterial).
#define CGLTF_IMPLEMENTATION
#include "cgltf.h"

#include "mesh.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

namespace {

// Transformación de las UV (KHR_texture_transform): escala, giro y desplazamiento, como
// matriz afín de 2x3 (ver Mesh::Material::baseUV).
void uvTransform(const cgltf_texture_view& v, float m[6]) {
    if (!v.has_transform) return;
    const cgltf_texture_transform& t = v.transform;
    const float c = std::cos(t.rotation), s = std::sin(t.rotation);
    const float r[6] = {c * t.scale[0], s * t.scale[1], t.offset[0], -s * t.scale[0], c * t.scale[1], t.offset[1]};
    for (int i = 0; i < 6; ++i) m[i] = r[i];
}

// Los bytes (PNG/JPG) de una textura metida en el archivo; vacío si no tiene.
std::vector<uint8_t> textureBytes(const cgltf_texture_view& v, const std::string& folder) {
    const cgltf_texture* t = v.texture;
    if (!t || !t->image) return {};
    if (!t->image->buffer_view) { // en un archivo aparte, junto al .gltf
        const char* uri = t->image->uri;
        if (!uri || std::strncmp(uri, "data:", 5) == 0 || std::strstr(uri, "..") || uri[0] == '/') return {};
        std::ifstream f(folder + uri, std::ios::binary);
        return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    }
    const cgltf_buffer_view* bv = t->image->buffer_view;
    const uint8_t* src = static_cast<const uint8_t*>(bv->buffer->data) + bv->offset;
    return {src, src + bv->size};
}

Mesh::Material translateMaterial(const cgltf_material& m, const std::string& folder, bool allPbr) {
    Mesh::Material out;
    out.name = m.name ? m.name : "";
    float metallic = 0.0f, roughness = 1.0f;
    if (m.has_pbr_metallic_roughness) {
        const cgltf_pbr_metallic_roughness& p = m.pbr_metallic_roughness;
        out.kd = Vec3(p.base_color_factor[0], p.base_color_factor[1], p.base_color_factor[2]);
        metallic = p.metallic_factor;
        roughness = p.roughness_factor;
        // La textura de color base, si está dentro del archivo (.glb) como PNG o JPG.
        out.textureData = textureBytes(p.base_color_texture, folder);
        uvTransform(p.base_color_texture, out.baseUV);
    }
    // Mapa de normales.
    out.normalTextureData = textureBytes(m.normal_texture, folder);
    if (!out.normalTextureData.empty()) {
        out.normalScale = m.normal_texture.scale;
        uvTransform(m.normal_texture, out.normalUV);
    }
    const float smooth = 1.0f - roughness;
    if (m.has_transmission && m.transmission.transmission_factor > 0.0f) {
        // Cristal: la versión GPU lo atraviesa (sin refracción: es una lámina fina) con un
        // tinte apenas verdoso. La versión CPU no sabe atravesarlo y usa la reflectividad.
        out.kd = Vec3(0.88f, 0.92f, 0.9f);
        out.reflectivity = 0.55f;
        out.transmission = m.transmission.transmission_factor;
    } else if (m.has_clearcoat && m.clearcoat.clearcoat_factor > 0.0f) {
        // Pintura de coche: color debajo y una capa de barniz que refleja encima. Aunque
        // el glTF la marque como metálica, si la tratamos como un espejo se pierde el color.
        out.reflectivity = 0.2f + 0.15f * m.clearcoat.clearcoat_factor;
        out.clearcoat = true;
    } else {
        // Metal: refleja más cuanto más pulido. No metal: apenas un brillo.
        out.reflectivity = metallic * std::pow(smooth, 1.5f) * 0.85f + (1.0f - metallic) * 0.05f * smooth;
    }
    // Emisión sin textura (faros, pilotos). Si la emisión viene de una textura no la usamos:
    // el factor suele ser (1, 1, 1) y la textura casi toda negra.
    if (!m.emissive_texture.texture) {
        float strength = m.has_emissive_strength ? m.emissive_strength.emissive_strength : 1.0f;
        out.emission = Vec3(m.emissive_factor[0], m.emissive_factor[1], m.emissive_factor[2]) * strength;
    }
    // Escenas exportadas con export_blend.py: todo lo que trae el material, sin traducir.
    const bool marked = m.extras.data && std::strstr(m.extras.data, "\"rt_pbr\"");
    if (marked || allPbr) {
        const char* extras = marked ? m.extras.data : "";
        out.pbr = true;
        out.leaf = std::strstr(extras, "\"rt_leaf\"") != nullptr;
        out.backdrop = std::strstr(extras, "\"rt_backdrop\"") != nullptr;
        out.decal = std::strstr(extras, "\"rt_decal\"") != nullptr;
        if (const char* s = std::strstr(extras, "\"rt_specular\":")) out.specular = float(std::atof(s + 14));
        out.metallic = metallic;
        out.roughness = roughness;
        out.roughTextureData = textureBytes(m.pbr_metallic_roughness.metallic_roughness_texture, folder);
        out.emissiveTextureData = textureBytes(m.emissive_texture, folder);
        out.alphaTest = m.alpha_mode != cgltf_alpha_mode_opaque;
        const float strength = m.has_emissive_strength ? m.emissive_strength.emissive_strength : 1.0f;
        out.emission = Vec3(m.emissive_factor[0], m.emissive_factor[1], m.emissive_factor[2]) * strength;
        if (out.transmission > 0.0f) {
            const float* c = m.pbr_metallic_roughness.base_color_factor;
            out.kd = Vec3(c[0], c[1], c[2]); // el tinte del cristal
        }
    }
    return out;
}

} // namespace

bool Mesh::loadGltf(const std::string& path, std::string& error) {
    cgltf_options options{};
    cgltf_data* data = nullptr;
    if (cgltf_parse_file(&options, path.c_str(), &data) != cgltf_result_success) {
        error = "No se pudo leer el glTF " + path;
        return false;
    }
    if (cgltf_load_buffers(&options, data, path.c_str()) != cgltf_result_success ||
        cgltf_validate(data) != cgltf_result_success) {
        cgltf_free(data);
        error = "glTF incompleto o no válido: " + path;
        return false;
    }
    for (size_t i = 0; i < data->materials_count; ++i) mats.push_back(translateMaterial(data->materials[i], path.substr(0, path.find_last_of('/') + 1), allPbr));

    std::vector<float> tmp;
    for (size_t ni = 0; ni < data->nodes_count; ++ni) {
        const cgltf_node& node = data->nodes[ni];
        if (!node.mesh) continue;
        nodeName.push_back(node.name ? node.name : "");
        float M[16]; // columna a columna
        cgltf_node_transform_world(&node, M);
        auto xformP = [&](const float* p) {
            return Vec3(M[0] * p[0] + M[4] * p[1] + M[8] * p[2] + M[12], M[1] * p[0] + M[5] * p[1] + M[9] * p[2] + M[13],
                        M[2] * p[0] + M[6] * p[1] + M[10] * p[2] + M[14]);
        };
        // Las normales se transforman con la inversa traspuesta; para no invertir la matriz
        // usamos los cofactores (proporcionales a ella, y luego se normaliza).
        const Vec3 c0(M[0], M[1], M[2]), c1(M[4], M[5], M[6]), c2(M[8], M[9], M[10]);
        const Vec3 r0 = cross(c1, c2), r1 = cross(c2, c0), r2 = cross(c0, c1);
        const bool flip = dot(c0, cross(c1, c2)) < 0.0f; // escala negativa: el orden de las esquinas se invierte
        auto xformN = [&](const float* n) {
            Vec3 v = r0 * n[0] + r1 * n[1] + r2 * n[2];
            float l = length(v);
            return l > 0 ? v / l : Vec3(0, 1, 0);
        };

        for (size_t pi = 0; pi < node.mesh->primitives_count; ++pi) {
            const cgltf_primitive& prim = node.mesh->primitives[pi];
            if (prim.type != cgltf_primitive_type_triangles) continue;
            const cgltf_accessor *aPos = nullptr, *aNrm = nullptr, *aTan = nullptr, *aUV[2] = {nullptr, nullptr};
            for (size_t k = 0; k < prim.attributes_count; ++k) {
                const cgltf_attribute& at = prim.attributes[k];
                if (at.type == cgltf_attribute_type_position) aPos = at.data;
                else if (at.type == cgltf_attribute_type_normal) aNrm = at.data;
                else if (at.type == cgltf_attribute_type_tangent) aTan = at.data;
                else if (at.type == cgltf_attribute_type_texcoord && at.index < 2) aUV[at.index] = at.data;
            }
            if (!aPos) continue;
            const int mat = prim.material ? int(prim.material - data->materials) : -1;
            const cgltf_texture_view* tv =
                prim.material && prim.material->has_pbr_metallic_roughness
                    ? &prim.material->pbr_metallic_roughness.base_color_texture
                    : nullptr;
            const cgltf_accessor* aTex = aUV[tv && tv->texcoord == 1 ? 1 : 0];

            // Vértices de esta primitiva.
            const uint32_t base = uint32_t(pos.size());
            const size_t nv = aPos->count;
            std::vector<Vec3> vn(nv, Vec3(0, 0, 0));
            std::vector<float> vuv(nv * 2, 0.0f);
            std::vector<float> vtan(nv * 4, 0.0f); // w = 0: sin tangente (se calcula luego)
            for (size_t v = 0; v < nv; ++v) {
                float p[3] = {0, 0, 0};
                cgltf_accessor_read_float(aPos, v, p, 3);
                pos.push_back(xformP(p));
                if (aNrm) {
                    float n[3] = {0, 1, 0};
                    cgltf_accessor_read_float(aNrm, v, n, 3);
                    vn[v] = xformN(n);
                }
                if (aTan) {
                    // Las tangentes van sobre la superficie: se transforman con la matriz tal cual.
                    float t[4] = {1, 0, 0, 1};
                    cgltf_accessor_read_float(aTan, v, t, 4);
                    Vec3 d = c0 * t[0] + c1 * t[1] + c2 * t[2];
                    if (length(d) > 0) {
                        d = normalize(d);
                        vtan[4 * v] = d.x; vtan[4 * v + 1] = d.y; vtan[4 * v + 2] = d.z;
                        vtan[4 * v + 3] = (t[3] < 0 ? -1.0f : 1.0f) * (flip ? -1.0f : 1.0f);
                    }
                }
                if (aTex) {
                    // Las UV se guardan tal cual: cada textura aplica su propia transformación.
                    float t[2] = {0, 0};
                    cgltf_accessor_read_float(aTex, v, t, 2);
                    vuv[2 * v] = t[0];
                    vuv[2 * v + 1] = t[1];
                }
            }
            // Triángulos (con índices o, si no hay, los vértices de 3 en 3).
            const size_t ni3 = prim.indices ? prim.indices->count : nv;
            for (size_t k = 0; k + 2 < ni3; k += 3) {
                uint32_t tri[3];
                for (int c = 0; c < 3; ++c)
                    tri[c] = uint32_t(prim.indices ? cgltf_accessor_read_index(prim.indices, k + size_t(c)) : k + size_t(c));
                if (flip) std::swap(tri[1], tri[2]);
                if (tri[0] >= nv || tri[1] >= nv || tri[2] >= nv) continue;
                const Vec3 fn = cross(pos[base + tri[1]] - pos[base + tri[0]], pos[base + tri[2]] - pos[base + tri[0]]);
                for (int c = 0; c < 3; ++c) {
                    idx.push_back(base + tri[c]);
                    Vec3 n = aNrm ? vn[tri[c]] : fn;
                    cnrm.push_back(length(n) > 0 ? normalize(n) : Vec3(0, 1, 0));
                    cuv.push_back(vuv[2 * tri[c]]);
                    cuv.push_back(vuv[2 * tri[c] + 1]);
                    for (int k = 0; k < 4; ++k) ctan.push_back(vtan[4 * tri[c] + size_t(k)]);
                }
                tmat.push_back(mat);
                if (gpuOnly) tnode.push_back(int(nodeName.size()) - 1);
            }
        }
    }
    cgltf_free(data);
    if (idx.empty()) {
        error = "El glTF no tiene triángulos: " + path;
        return false;
    }
    // Normales por vértice (las usa la versión CPU): media ponderada por el área.
    nrm.assign(pos.size(), Vec3(0, 0, 0));
    for (size_t t = 0; t < idx.size(); t += 3) {
        const Vec3 &a = pos[idx[t]], &b = pos[idx[t + 1]], &c = pos[idx[t + 2]];
        Vec3 fn = cross(b - a, c - a);
        for (int k = 0; k < 3; ++k) nrm[idx[t + k]] += fn;
    }
    for (Vec3& n : nrm) n = length(n) > 0 ? normalize(n) : Vec3(0, 1, 0);
    computeMissingTangents();
    build();
    return true;
}
