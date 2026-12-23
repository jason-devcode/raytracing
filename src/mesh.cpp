#include "mesh.h"

#include <algorithm>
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

bool Mesh::load(const std::string& path, std::string& error) {
    std::ifstream in(path);
    if (!in) {
        error = "No se pudo abrir " + path;
        return false;
    }
    std::vector<Vec3> fileNormals;
    std::vector<int> faceNormals; // índice de "vn" por vértice de cada triángulo (-1 = no hay)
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
        } else if (tag == "f") {
            // Cada vértice puede ser "v", "v/vt", "v//vn" o "v/vt/vn".
            std::vector<int> vs, ns;
            std::string tok;
            while (ss >> tok) {
                int v = 0, n = 0;
                const char* s = tok.c_str();
                v = std::atoi(s);
                const char* slash1 = std::strchr(s, '/');
                if (slash1) {
                    const char* slash2 = std::strchr(slash1 + 1, '/');
                    if (slash2) n = std::atoi(slash2 + 1);
                }
                vs.push_back(resolve(v, pos.size()));
                ns.push_back(n != 0 ? resolve(n, fileNormals.size()) : -1);
            }
            // Polígonos de más de 3 lados: abanico de triángulos desde el primer vértice.
            for (size_t k = 1; k + 1 < vs.size(); ++k) {
                idx.push_back(uint32_t(vs[0]));
                idx.push_back(uint32_t(vs[k]));
                idx.push_back(uint32_t(vs[k + 1]));
                faceNormals.push_back(ns[0]);
                faceNormals.push_back(ns[k]);
                faceNormals.push_back(ns[k + 1]);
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

    // Normales por vértice: las del archivo si las trae; si no, la media de las caras que
    // comparten el vértice, ponderada por su área (así las superficies curvas se ven suaves).
    nrm.assign(pos.size(), Vec3(0, 0, 0));
    bool useFile = !fileNormals.empty() &&
                   std::all_of(faceNormals.begin(), faceNormals.end(), [](int n) { return n >= 0; });
    if (useFile) {
        for (size_t k = 0; k < idx.size(); ++k) nrm[idx[k]] = fileNormals[faceNormals[k]];
    } else {
        for (size_t t = 0; t < idx.size(); t += 3) {
            const Vec3 &a = pos[idx[t]], &b = pos[idx[t + 1]], &c = pos[idx[t + 2]];
            Vec3 fn = cross(b - a, c - a); // su longitud es el doble del área: pondera sola
            for (int k = 0; k < 3; ++k) nrm[idx[t + k]] += fn;
        }
    }
    for (Vec3& n : nrm) n = length(n) > 0 ? normalize(n) : Vec3(0, 1, 0);

    build();
    return true;
}

// ---------------------------------------------------------------- Construcción del BVH (SAH)
//
// Para partir un nodo se prueban varios cortes (16 "cubetas" en el eje más largo) y se
// elige el que minimiza la heurística SAH: coste ≈ área(izq) · nº(izq) + área(der) · nº(der).
// La idea: la probabilidad de que un rayo toque una caja es proporcional a su área, así que
// conviene cajas pequeñas con muchos triángulos y cajas grandes con pocos.

void Mesh::build() {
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
    for (int t = 0; t < n; ++t)
        for (int k = 0; k < 3; ++k) newIdx[3 * t + k] = idx[3 * order[t] + k];
    idx.swap(newIdx);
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
    const Vec3 &n0 = nrm[idx[3 * t]], &n1 = nrm[idx[3 * t + 1]], &n2 = nrm[idx[3 * t + 2]];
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
