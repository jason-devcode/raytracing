#include "mesh.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>

static constexpr float kTriEps = 1e-3f; // como kEps del raytracer: ignorar impactos pegados al origen
static constexpr int kLeafSize = 4;
static constexpr int kBins = 16;

static Vec3 vmin(const Vec3& a, const Vec3& b) { return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)}; }
static Vec3 vmax(const Vec3& a, const Vec3& b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}; }
static float axis(const Vec3& v, int a) { return a == 0 ? v.x : a == 1 ? v.y : v.z; }
static float area(const Vec3& lo, const Vec3& hi) {
    Vec3 e = hi - lo;
    return (e.x < 0) ? 0.0f : 2.0f * (e.x * e.y + e.y * e.z + e.z * e.x);
}

// ---------------------------------------------------------------- Carga del .obj

// Lee un .mtl: por cada "newmtl", su color difuso (Kd) y su textura (map_Kd).
bool Mesh::loadMtl(const std::string& path) {
    std::ifstream in(path);
    if (!in) return false;
    const std::string dir = path.substr(0, path.find_last_of('/') + 1);
    std::string line;
    Material* cur = nullptr;
    float ks = 0.0f;
    while (std::getline(in, line)) {
        std::istringstream ss(line);
        std::string tag;
        ss >> tag;
        if (tag == "newmtl") {
            mats.push_back({});
            cur = &mats.back();
            ss >> cur->name;
        } else if (!cur) {
            continue;
        } else if (tag == "Kd") {
            ss >> cur->kd.x >> cur->kd.y >> cur->kd.z;
        } else if (tag == "Ks") {
            float r, g, b;
            ss >> r >> g >> b;
            ks = (r + g + b) / 3.0f;
            if (ks > 0.0f) cur->reflectivity = std::min(0.9f, ks);
        } else if (tag == "map_Kd") {
            std::string file;
            std::getline(ss >> std::ws, file);
            while (!file.empty() && (file.back() == '\r' || file.back() == ' ')) file.pop_back();
            if (!file.empty()) cur->texture = file[0] == '/' ? file : dir + file;
        }
    }
    // Muchos .mtl (como el del coche) no dicen nada del brillo (Ks = 0). Ponemos uno
    // razonable según el nombre: cristales que reflejan, neumáticos mates, pintura con barniz.
    for (Material& m : mats) {
        std::string n = m.name;
        for (char& c : n) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (n.find("glass") != std::string::npos || n.find("transparent") != std::string::npos) m.reflectivity = 0.55f;
        else if (n.find("tire") != std::string::npos || n.find("tyre") != std::string::npos ||
                 n.find("wheel") != std::string::npos || n.find("rubber") != std::string::npos)
            m.reflectivity = 0.03f;
        else if (n.find("black") != std::string::npos) m.reflectivity = 0.12f;
        else if (m.reflectivity == 0.2f) m.reflectivity = 0.25f; // pintura con barniz
    }
    return true;
}

bool Mesh::load(const std::string& path, std::string& error) {
    std::string ext = path.substr(path.find_last_of('.') + 1);
    for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (ext == "glb" || ext == "gltf") return loadGltf(path, error);
    std::ifstream in(path);
    if (!in) {
        error = "No se pudo abrir " + path;
        return false;
    }
    const std::string dir = path.substr(0, path.find_last_of('/') + 1);
    std::vector<Vec3> fileNormals;
    std::vector<float> fileUVs;               // 2 por "vt"
    std::vector<int> cornerN, cornerT;        // índice de "vn" / "vt" por esquina (-1 = no hay)
    std::vector<std::string> pendingMat;      // nombre del material de cada triángulo
    std::string currentMat;
    std::string line;
    // Índices del .obj: empiezan en 1, y los negativos cuentan desde el final.
    auto resolve = [](int i, size_t n) { return i > 0 ? i - 1 : int(n) + i; };
    while (std::getline(in, line)) {
        std::istringstream ss(line);
        std::string tag;
        ss >> tag;
        if (tag == "v") {
            Vec3 p;
            ss >> p.x >> p.y >> p.z;
            pos.push_back(p);
        } else if (tag == "vn") {
            Vec3 n;
            ss >> n.x >> n.y >> n.z;
            fileNormals.push_back(n);
        } else if (tag == "vt") {
            float u = 0, v = 0;
            ss >> u >> v;
            fileUVs.push_back(u);
            fileUVs.push_back(v);
        } else if (tag == "mtllib") {
            std::string file;
            std::getline(ss >> std::ws, file);
            while (!file.empty() && (file.back() == '\r' || file.back() == ' ')) file.pop_back();
            loadMtl(file.empty() || file[0] == '/' ? file : dir + file);
        } else if (tag == "usemtl") {
            ss >> currentMat;
        } else if (tag == "f") {
            // Cada vértice puede ser "v", "v/vt", "v//vn" o "v/vt/vn".
            std::vector<int> vs, ts, ns;
            std::string tok;
            while (ss >> tok) {
                int v = std::atoi(tok.c_str()), t = 0, n = 0;
                size_t s1 = tok.find('/');
                if (s1 != std::string::npos) {
                    size_t s2 = tok.find('/', s1 + 1);
                    if (s2 != s1 + 1) t = std::atoi(tok.c_str() + s1 + 1);
                    if (s2 != std::string::npos) n = std::atoi(tok.c_str() + s2 + 1);
                }
                vs.push_back(resolve(v, pos.size()));
                ts.push_back(t != 0 ? resolve(t, fileUVs.size() / 2) : -1);
                ns.push_back(n != 0 ? resolve(n, fileNormals.size()) : -1);
            }
            // Polígonos de más de 3 lados: abanico de triángulos desde el primer vértice.
            for (size_t k = 1; k + 1 < vs.size(); ++k) {
                for (size_t c : {size_t(0), k, k + 1}) {
                    idx.push_back(uint32_t(vs[c]));
                    cornerT.push_back(ts[c]);
                    cornerN.push_back(ns[c]);
                }
                pendingMat.push_back(currentMat);
            }
        }
    }
    if (idx.empty()) {
        error = "El .obj no tiene caras: " + path;
        return false;
    }
    for (uint32_t i : idx)
        if (i >= pos.size()) {
            error = "Índice de vértice fuera de rango en " + path;
            return false;
        }

    // Normales por vértice (las usa la versión CPU): la media de las caras que comparten el
    // vértice, ponderada por su área (así las superficies curvas se ven suaves).
    nrm.assign(pos.size(), Vec3(0, 0, 0));
    for (size_t t = 0; t < idx.size(); t += 3) {
        const Vec3 &a = pos[idx[t]], &b = pos[idx[t + 1]], &c = pos[idx[t + 2]];
        Vec3 fn = cross(b - a, c - a); // su longitud es el doble del área: pondera sola
        for (int k = 0; k < 3; ++k) nrm[idx[t + k]] += fn;
    }
    for (Vec3& n : nrm) n = length(n) > 0 ? normalize(n) : Vec3(0, 1, 0);

    // Por esquina: la normal del archivo si la trae (respeta las aristas vivas), si no la
    // del vértice; y la UV del archivo si la trae.
    const size_t corners = idx.size();
    cnrm.resize(corners);
    cuv.assign(corners * 2, 0.0f);
    for (size_t c = 0; c < corners; ++c) {
        int n = cornerN[c], t = cornerT[c];
        cnrm[c] = (n >= 0 && size_t(n) < fileNormals.size() && length(fileNormals[size_t(n)]) > 0)
                      ? normalize(fileNormals[size_t(n)])
                      : nrm[idx[c]];
        if (t >= 0 && size_t(t) * 2 + 1 < fileUVs.size()) {
            cuv[2 * c] = fileUVs[2 * size_t(t)];
            cuv[2 * c + 1] = fileUVs[2 * size_t(t) + 1];
        }
    }
    // Material de cada triángulo, por nombre.
    tmat.assign(corners / 3, -1);
    for (size_t t = 0; t < tmat.size(); ++t)
        for (size_t m = 0; m < mats.size(); ++m)
            if (mats[m].name == pendingMat[t]) tmat[t] = int(m);

    ctan.assign(corners * 4, 0.0f);
    computeMissingTangents();
    build();
    return true;
}

void Mesh::setTriangles(std::vector<Vec3> positions, std::vector<uint32_t> indices, std::vector<float> cornerUV) {
    pos = std::move(positions);
    idx = std::move(indices);
    cuv = std::move(cornerUV);
    cuv.resize(idx.size() * 2, 0.0f);
    mats.clear();
    tmat.assign(idx.size() / 3, -1);
    cnrm.resize(idx.size());
    nrm.assign(pos.size(), Vec3(0, 0, 0));
    for (size_t t = 0; t < idx.size(); t += 3) {
        const Vec3 &a = pos[idx[t]], &b = pos[idx[t + 1]], &c = pos[idx[t + 2]];
        Vec3 fn = cross(b - a, c - a);
        const Vec3 n = length(fn) > 0 ? normalize(fn) : Vec3(0, 1, 0);
        for (int k = 0; k < 3; ++k) {
            cnrm[t + size_t(k)] = n;
            nrm[idx[t + size_t(k)]] += fn;
        }
    }
    for (Vec3& n : nrm) n = length(n) > 0 ? normalize(n) : Vec3(0, 1, 0);
    ctan.assign(idx.size() * 4, 0.0f);
    computeMissingTangents();
    build();
}

void Mesh::setParts(std::vector<Vec3> positions, std::vector<uint32_t> indices, std::vector<Vec3> cornerNormal,
                    std::vector<float> cornerUV, std::vector<int> triangleMaterial, std::vector<Material> materials) {
    pos = std::move(positions);
    idx = std::move(indices);
    cnrm = std::move(cornerNormal);
    cuv = std::move(cornerUV);
    tmat = std::move(triangleMaterial);
    mats = std::move(materials);
    ctan.assign(idx.size() * 4, 0.0f);
    computeMissingTangents();
    build();
}

void Mesh::computeMissingTangents() {
    for (size_t t = 0; t < idx.size() / 3; ++t) {
        const Vec3 &p0 = pos[idx[3 * t]], &p1 = pos[idx[3 * t + 1]], &p2 = pos[idx[3 * t + 2]];
        const float* uv = &cuv[6 * t];
        const Vec3 e1 = p1 - p0, e2 = p2 - p0;
        const float du1 = uv[2] - uv[0], dv1 = uv[3] - uv[1], du2 = uv[4] - uv[0], dv2 = uv[5] - uv[1];
        const float det = du1 * dv2 - du2 * dv1;
        // Resolver e = du·T + dv·B en el triángulo: T = dp/du, B = dp/dv.
        Vec3 T(1, 0, 0), B(0, 0, 1);
        if (std::fabs(det) > 1e-12f) {
            T = (e1 * dv2 - e2 * dv1) / det;
            B = (e2 * du1 - e1 * du2) / det;
        }
        for (int k = 0; k < 3; ++k) {
            float* tg = &ctan[4 * (3 * t + size_t(k))];
            if (tg[3] != 0.0f) continue; // ya la traía el archivo
            const Vec3& n = cnrm[3 * t + size_t(k)];
            Vec3 o = T - n * dot(n, T); // ortogonal a la normal (Gram-Schmidt)
            if (length(o) < 1e-12f) o = std::fabs(n.x) < 0.9f ? cross(n, Vec3(1, 0, 0)) : cross(n, Vec3(0, 1, 0));
            o = normalize(o);
            tg[0] = o.x; tg[1] = o.y; tg[2] = o.z;
            tg[3] = dot(cross(n, o), B) < 0.0f ? -1.0f : 1.0f;
        }
    }
}

// ---------------------------------------------------------------- Construcción del BVH (SAH)
//
// Para partir un nodo se prueban varios cortes (16 "cubetas" en el eje más largo) y se
// elige el que minimiza la heurística SAH: coste ≈ área(izq) · nº(izq) + área(der) · nº(der).
// La idea: la probabilidad de que un rayo toque una caja es proporcional a su área, así que
// conviene cajas pequeñas con muchos triángulos y cajas grandes con pocos.

void Mesh::build() {
    if (gpuOnly) {
        bmin = bmax = pos[idx[0]];
        for (uint32_t i : idx) {
            bmin = vmin(bmin, pos[i]);
            bmax = vmax(bmax, pos[i]);
        }
        return;
    }
    const int n = int(idx.size() / 3);
    std::vector<Vec3> centroids(n), tmin(n), tmax(n);
    for (int t = 0; t < n; ++t) {
        const Vec3 &a = pos[idx[3 * t]], &b = pos[idx[3 * t + 1]], &c = pos[idx[3 * t + 2]];
        tmin[t] = vmin(a, vmin(b, c));
        tmax[t] = vmax(a, vmax(b, c));
        centroids[t] = (a + b + c) * (1.0f / 3.0f);
    }
    std::vector<int> order(n);
    for (int t = 0; t < n; ++t) order[t] = t;
    nodes.clear();
    nodes.reserve(2 * n);
    nodes.push_back({});
    buildNode(0, 0, n, order, centroids, tmin, tmax, 0);
    bmin = nodes[0].bmin;
    bmax = nodes[0].bmax;

    // Reordenar los triángulos según el BVH (así cada hoja es un rango contiguo) y
    // precalcular lo que necesita Möller-Trumbore.
    std::vector<uint32_t> newIdx(idx.size());
    std::vector<Vec3> newN(cnrm.size());
    std::vector<float> newUV(cuv.size());
    std::vector<float> newTan(ctan.size());
    std::vector<int> newMat(tmat.size());
    for (int t = 0; t < n; ++t) {
        const int o = order[t];
        for (int k = 0; k < 3; ++k) {
            newIdx[3 * t + k] = idx[3 * o + k];
            newN[3 * t + k] = cnrm[3 * o + k];
            newUV[2 * (3 * t + k)] = cuv[2 * (3 * o + k)];
            newUV[2 * (3 * t + k) + 1] = cuv[2 * (3 * o + k) + 1];
            for (int c = 0; c < 4; ++c) newTan[4 * (3 * t + k) + c] = ctan[4 * (3 * o + k) + c];
        }
        newMat[t] = tmat[o];
    }
    idx.swap(newIdx);
    cnrm.swap(newN);
    cuv.swap(newUV);
    ctan.swap(newTan);
    tmat.swap(newMat);
    for (auto* v : {&p0x, &p0y, &p0z, &e1x, &e1y, &e1z, &e2x, &e2y, &e2z}) v->resize(n);
    for (int t = 0; t < n; ++t) {
        const Vec3 &a = pos[idx[3 * t]], &b = pos[idx[3 * t + 1]], &c = pos[idx[3 * t + 2]];
        Vec3 e1 = b - a, e2 = c - a;
        p0x[t] = a.x; p0y[t] = a.y; p0z[t] = a.z;
        e1x[t] = e1.x; e1y[t] = e1.y; e1z[t] = e1.z;
        e2x[t] = e2.x; e2y[t] = e2.y; e2z[t] = e2.z;
    }
}

int Mesh::buildNode(int ni, int begin, int end, std::vector<int>& order, const std::vector<Vec3>& centroids,
                    const std::vector<Vec3>& tmin, const std::vector<Vec3>& tmax, int depth) {
    Vec3 lo(1e30f, 1e30f, 1e30f), hi(-1e30f, -1e30f, -1e30f), clo = lo, chi = hi;
    for (int i = begin; i < end; ++i) {
        lo = vmin(lo, tmin[order[i]]);
        hi = vmax(hi, tmax[order[i]]);
        clo = vmin(clo, centroids[order[i]]);
        chi = vmax(chi, centroids[order[i]]);
    }
    nodes[ni].bmin = lo;
    nodes[ni].bmax = hi;
    const int count = end - begin;
    auto makeLeaf = [&] {
        nodes[ni].first = begin;
        nodes[ni].count = count;
        return ni;
    };
    if (count <= kLeafSize || depth > 40) return makeLeaf();

    // Eje más largo de los centroides.
    Vec3 ext = chi - clo;
    int ax = ext.x > ext.y && ext.x > ext.z ? 0 : (ext.y > ext.z ? 1 : 2);
    float a0 = axis(clo, ax), a1 = axis(chi, ax);
    if (a1 - a0 < 1e-9f) return makeLeaf();

    // Repartir en cubetas y evaluar el SAH de cada corte.
    struct Bin { Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f}; int n = 0; } bins[kBins];
    auto binOf = [&](int t) {
        int b = int((axis(centroids[t], ax) - a0) / (a1 - a0) * kBins);
        return std::clamp(b, 0, kBins - 1);
    };
    for (int i = begin; i < end; ++i) {
        Bin& b = bins[binOf(order[i])];
        b.lo = vmin(b.lo, tmin[order[i]]);
        b.hi = vmax(b.hi, tmax[order[i]]);
        b.n++;
    }
    float bestCost = 1e30f;
    int bestSplit = -1;
    for (int s = 1; s < kBins; ++s) {
        Vec3 llo(1e30f, 1e30f, 1e30f), lhi(-1e30f, -1e30f, -1e30f), rlo = llo, rhi = lhi;
        int nl = 0, nr = 0;
        for (int b = 0; b < s; ++b) { llo = vmin(llo, bins[b].lo); lhi = vmax(lhi, bins[b].hi); nl += bins[b].n; }
        for (int b = s; b < kBins; ++b) { rlo = vmin(rlo, bins[b].lo); rhi = vmax(rhi, bins[b].hi); nr += bins[b].n; }
        if (nl == 0 || nr == 0) continue;
        float cost = area(llo, lhi) * nl + area(rlo, rhi) * nr;
        if (cost < bestCost) { bestCost = cost; bestSplit = s; }
    }
    // Si partir no sale más barato que probar todos los triángulos, hoja.
    if (bestSplit < 0 || bestCost >= area(lo, hi) * count) {
        if (count <= 16) return makeLeaf();
        bestSplit = kBins / 2; // nodo grande: partir por la mitad igualmente
    }
    int* mid = std::partition(order.data() + begin, order.data() + end, [&](int t) { return binOf(t) < bestSplit; });
    int m = int(mid - order.data());
    if (m == begin || m == end) m = begin + count / 2;

    int left = int(nodes.size());
    nodes.push_back({});
    nodes.push_back({});
    nodes[ni].first = left;
    nodes[ni].count = 0;
    buildNode(left, begin, m, order, centroids, tmin, tmax, depth + 1);
    buildNode(left + 1, m, end, order, centroids, tmin, tmax, depth + 1);
    return ni;
}

// ---------------------------------------------------------------- Recorrido escalar

// Rayo contra caja (método de las "losas"): la t de entrada es la mayor de las entradas
// en x, y, z, y la de salida la menor de las salidas.
static bool hitBox(const Vec3& lo, const Vec3& hi, const Vec3& o, const Vec3& inv, float tMax, float& tNear) {
    float tx0 = (lo.x - o.x) * inv.x, tx1 = (hi.x - o.x) * inv.x;
    float ty0 = (lo.y - o.y) * inv.y, ty1 = (hi.y - o.y) * inv.y;
    float tz0 = (lo.z - o.z) * inv.z, tz1 = (hi.z - o.z) * inv.z;
    float tn = std::max(std::max(std::min(tx0, tx1), std::min(ty0, ty1)), std::min(tz0, tz1));
    float tf = std::min(std::min(std::max(tx0, tx1), std::max(ty0, ty1)), std::max(tz0, tz1));
    tNear = tn;
    return tn <= tf && tf >= 0.0f && tn < tMax;
}

static float safeInv(float d) { return std::fabs(d) > 1e-12f ? 1.0f / d : (d >= 0 ? 1e30f : -1e30f); }

bool Mesh::intersect(const Vec3& o, const Vec3& d, float tMax, bool anyHit, float& tOut, int& triOut, float& uOut,
                     float& vOut) const {
    if (nodes.empty()) return false;
    const Vec3 inv(safeInv(d.x), safeInv(d.y), safeInv(d.z));
    int stack[64], sp = 0;
    stack[sp++] = 0;
    bool found = false;
    float best = tMax;
    while (sp > 0) {
        const Node& nd = nodes[stack[--sp]];
        float tn;
        if (!hitBox(nd.bmin, nd.bmax, o, inv, best, tn)) continue;
        if (nd.count > 0) {
            // Möller-Trumbore: resuelve o + t·d = p0 + u·e1 + v·e2 con la regla de Cramer.
            for (int t = nd.first; t < nd.first + nd.count; ++t) {
                Vec3 e1(e1x[t], e1y[t], e1z[t]), e2(e2x[t], e2y[t], e2z[t]);
                Vec3 pv = cross(d, e2);
                float det = dot(e1, pv);
                if (std::fabs(det) < 1e-12f) continue; // rayo paralelo al triángulo
                float invDet = 1.0f / det;
                Vec3 tv = o - Vec3(p0x[t], p0y[t], p0z[t]);
                float u = dot(tv, pv) * invDet;
                if (u < 0.0f || u > 1.0f) continue;
                Vec3 qv = cross(tv, e1);
                float v = dot(d, qv) * invDet;
                if (v < 0.0f || u + v > 1.0f) continue;
                float tt = dot(e2, qv) * invDet;
                if (tt > kTriEps && tt < best) {
                    best = tt;
                    tOut = tt; triOut = t; uOut = u; vOut = v;
                    found = true;
                    if (anyHit) return true;
                }
            }
        } else {
            // Visitar primero el hijo más cercano: si choca, el lejano se puede descartar.
            float tl, tr;
            bool hl = hitBox(nodes[nd.first].bmin, nodes[nd.first].bmax, o, inv, best, tl);
            bool hr = hitBox(nodes[nd.first + 1].bmin, nodes[nd.first + 1].bmax, o, inv, best, tr);
            if (hl && hr) {
                if (tl <= tr) { stack[sp++] = nd.first + 1; stack[sp++] = nd.first; }
                else          { stack[sp++] = nd.first;     stack[sp++] = nd.first + 1; }
            } else if (hl) stack[sp++] = nd.first;
            else if (hr) stack[sp++] = nd.first + 1;
        }
    }
    return found;
}

float Mesh::maxRadiusXZ(const Vec3& c) const {
    float r2 = 0.0f;
    for (const Vec3& p : pos) r2 = std::max(r2, (p.x - c.x) * (p.x - c.x) + (p.z - c.z) * (p.z - c.z));
    return std::sqrt(r2);
}

Vec3 Mesh::normalAt(int t, float u, float v) const {
    const Vec3 &n0 = cnrm[3 * t], &n1 = cnrm[3 * t + 1], &n2 = cnrm[3 * t + 2];
    Vec3 n = n0 * (1.0f - u - v) + n1 * u + n2 * v;
    // Si las normales de los vértices se anulan entre sí, normalizar daría NaN: usamos la
    // normal geométrica de la cara.
    if (dot(n, n) < 1e-12f) n = cross(Vec3(e1x[t], e1y[t], e1z[t]), Vec3(e2x[t], e2y[t], e2z[t]));
    return normalize(n);
}

// ---------------------------------------------------------------- Recorrido en paquetes
//
// Los W rayos recorren el árbol JUNTOS: se baja a un nodo si su caja la toca al menos un
// carril activo (que aún no haya encontrado algo más cerca). Los rayos de un bloque 4x4
// son casi paralelos, así que casi siempre quieren visitar los mismos nodos.

simd::vmask Mesh::intersectPacket(const simd::vfloat o[3], const simd::vfloat d[3], simd::vmask active,
                                  bool anyHit, simd::vfloat& tBest, simd::vint& triOut, simd::vfloat& uOut,
                                  simd::vfloat& vOut) const {
    using namespace simd;
    vmask found = maskNone();
    if (nodes.empty() || !any(active)) return found;
    vfloat inv[3];
    for (int a = 0; a < 3; ++a) {
        vmask tiny = abs(d[a]) < set1(1e-12f);
        vfloat safe = select(tiny, set1(1.0f), d[a]);
        inv[a] = select(tiny, select(d[a] >= set1(0.0f), set1(1e30f), set1(-1e30f)), set1(1.0f) / safe);
    }
    auto boxTest = [&](const Node& nd) {
        vfloat tx0 = (set1(nd.bmin.x) - o[0]) * inv[0], tx1 = (set1(nd.bmax.x) - o[0]) * inv[0];
        vfloat ty0 = (set1(nd.bmin.y) - o[1]) * inv[1], ty1 = (set1(nd.bmax.y) - o[1]) * inv[1];
        vfloat tz0 = (set1(nd.bmin.z) - o[2]) * inv[2], tz1 = (set1(nd.bmax.z) - o[2]) * inv[2];
        vfloat tn = max(max(min(tx0, tx1), min(ty0, ty1)), min(tz0, tz1));
        vfloat tf = min(min(max(tx0, tx1), max(ty0, ty1)), max(tz0, tz1));
        return active & (tn <= tf) & (tf >= set1(0.0f)) & (tn < tBest);
    };
    int stack[64], sp = 0;
    stack[sp++] = 0;
    while (sp > 0) {
        const Node& nd = nodes[stack[--sp]];
        if (!any(boxTest(nd))) continue;
        if (nd.count == 0) {
            stack[sp++] = nd.first + 1;
            stack[sp++] = nd.first;
            continue;
        }
        for (int t = nd.first; t < nd.first + nd.count; ++t) {
            // Möller-Trumbore con el triángulo repetido en todos los carriles.
            vfloat ex1 = set1(e1x[t]), ey1 = set1(e1y[t]), ez1 = set1(e1z[t]);
            vfloat ex2 = set1(e2x[t]), ey2 = set1(e2y[t]), ez2 = set1(e2z[t]);
            vfloat px = d[1] * ez2 - d[2] * ey2, py = d[2] * ex2 - d[0] * ez2, pz = d[0] * ey2 - d[1] * ex2;
            vfloat det = ex1 * px + ey1 * py + ez1 * pz;
            vmask ok = active & (abs(det) > set1(1e-12f));
            if (!any(ok)) continue;
            vfloat invDet = set1(1.0f) / select(ok, det, set1(1.0f));
            vfloat tx = o[0] - set1(p0x[t]), ty = o[1] - set1(p0y[t]), tz = o[2] - set1(p0z[t]);
            vfloat u = (tx * px + ty * py + tz * pz) * invDet;
            vfloat qx = ty * ez1 - tz * ey1, qy = tz * ex1 - tx * ez1, qz = tx * ey1 - ty * ex1;
            vfloat v = (d[0] * qx + d[1] * qy + d[2] * qz) * invDet;
            vfloat tt = (ex2 * qx + ey2 * qy + ez2 * qz) * invDet;
            vmask hit = ok & (u >= set1(0.0f)) & (v >= set1(0.0f)) & ((u + v) <= set1(1.0f)) &
                        (tt > set1(kTriEps)) & (tt < tBest);
            if (!any(hit)) continue;
            tBest = select(hit, tt, tBest);
            uOut = select(hit, u, uOut);
            vOut = select(hit, v, vOut);
            triOut = select(hit, set1i(t), triOut);
            found = found | hit;
            if (anyHit) active = active & ~hit; // ya tienen sombra: no hace falta seguir
        }
        if (anyHit && !any(active)) break;
    }
    return found;
}
