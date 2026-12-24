#include "bc7.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace {

// Se usa sólo el modo 6 de los ocho que tiene BC7: una recta en el espacio RGBA (dos extremos de 7 bits por
// canal más uno compartido) y, por píxel, 4 bits que dicen en qué punto de la recta cae. Es el que mejor va
// con texturas de materiales, y vale igual para color, alfa, normales y rugosidad.
constexpr int kWeights[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

struct Endpoint {
    int q[4], p; // 7 bits por canal y el bit compartido
    int value(int c) const { return (q[c] << 1) | p; }
};

Endpoint quantize(const float v[4]) {
    Endpoint best{};
    float bestError = 1e9f;
    for (int p = 0; p < 2; ++p) {
        Endpoint e{{}, p};
        float error = 0;
        for (int c = 0; c < 4; ++c) {
            e.q[c] = std::clamp(int(std::lround((v[c] - float(p)) * 0.5f)), 0, 127);
            const float d = v[c] - float(e.value(c));
            error += d * d;
        }
        if (error < bestError) {
            bestError = error;
            best = e;
        }
    }
    return best;
}

// Reparte los píxeles por la recta y devuelve el error.
float assign(const float px[16][4], const Endpoint& a, const Endpoint& b, int index[16]) {
    float A[4], D[4], len = 0;
    for (int c = 0; c < 4; ++c) {
        A[c] = float(a.value(c));
        D[c] = float(b.value(c)) - A[c];
        len += D[c] * D[c];
    }
    const float inv = len > 0 ? 1.0f / len : 0.0f;
    float error = 0;
    for (int i = 0; i < 16; ++i) {
        float t = 0;
        for (int c = 0; c < 4; ++c) t += (px[i][c] - A[c]) * D[c];
        const int k = std::clamp(int(t * inv * 15.0f + 0.5f), 0, 15); // los pesos son casi uniformes
        index[i] = k;
        const float w = float(kWeights[k]) / 64.0f;
        for (int c = 0; c < 4; ++c) {
            const float d = px[i][c] - (A[c] + D[c] * w);
            error += d * d;
        }
    }
    return error;
}

struct BitWriter {
    uint64_t w[2] = {0, 0};
    int at = 0;
    void put(uint64_t v, int bits) {
        w[at >> 6] |= v << (at & 63);
        if ((at & 63) + bits > 64) w[1] |= v >> (64 - (at & 63));
        at += bits;
    }
};

void encodeBlock(const float px[16][4], uint8_t* out) {
    float mean[4] = {}, lo[4], hi[4];
    for (int c = 0; c < 4; ++c) {
        lo[c] = hi[c] = px[0][c];
        for (int i = 0; i < 16; ++i) {
            mean[c] += px[i][c] / 16.0f;
            lo[c] = std::min(lo[c], px[i][c]);
            hi[c] = std::max(hi[c], px[i][c]);
        }
    }
    // La recta: el eje principal de los colores del bloque (iterando la covarianza).
    float cov[4][4] = {}, axis[4];
    for (int i = 0; i < 16; ++i)
        for (int a = 0; a < 4; ++a)
            for (int b = 0; b < 4; ++b) cov[a][b] += (px[i][a] - mean[a]) * (px[i][b] - mean[b]);
    for (int c = 0; c < 4; ++c) axis[c] = hi[c] - lo[c];
    for (int k = 0; k < 6; ++k) {
        float n[4] = {}, m = 0;
        for (int a = 0; a < 4; ++a) {
            for (int b = 0; b < 4; ++b) n[a] += cov[a][b] * axis[b];
            m = std::max(m, std::fabs(n[a]));
        }
        if (m < 1e-6f) break;
        for (int a = 0; a < 4; ++a) axis[a] = n[a] / m;
    }
    float len = 0, t0 = 1e9f, t1 = -1e9f;
    for (float a : axis) len += a * a;
    if (len > 0) {
        for (int i = 0; i < 16; ++i) {
            float t = 0;
            for (int c = 0; c < 4; ++c) t += (px[i][c] - mean[c]) * axis[c];
            t0 = std::min(t0, t / len);
            t1 = std::max(t1, t / len);
        }
    } else {
        t0 = t1 = 0;
    }
    float e0[4], e1[4];
    for (int c = 0; c < 4; ++c) {
        e0[c] = std::clamp(mean[c] + axis[c] * t0, 0.0f, 255.0f);
        e1[c] = std::clamp(mean[c] + axis[c] * t1, 0.0f, 255.0f);
    }
    Endpoint a = quantize(e0), b = quantize(e1);
    int index[16];
    float error = assign(px, a, b, index);
    // Un par de ajustes: con el reparto hecho, los extremos que mejor le van (mínimos cuadrados).
    for (int k = 0; k < 2 && error > 1.0f; ++k) {
        float aa = 0, ab = 0, bb = 0, ax[4] = {}, bx[4] = {};
        for (int i = 0; i < 16; ++i) {
            const float w = float(kWeights[index[i]]) / 64.0f, u = 1.0f - w;
            aa += u * u;
            ab += u * w;
            bb += w * w;
            for (int c = 0; c < 4; ++c) {
                ax[c] += u * px[i][c];
                bx[c] += w * px[i][c];
            }
        }
        const float det = aa * bb - ab * ab;
        if (std::fabs(det) < 1e-4f) break;
        for (int c = 0; c < 4; ++c) {
            e0[c] = std::clamp((bb * ax[c] - ab * bx[c]) / det, 0.0f, 255.0f);
            e1[c] = std::clamp((aa * bx[c] - ab * ax[c]) / det, 0.0f, 255.0f);
        }
        const Endpoint na = quantize(e0), nb = quantize(e1);
        int ni[16];
        const float ne = assign(px, na, nb, ni);
        if (ne >= error) break;
        error = ne;
        a = na;
        b = nb;
        std::memcpy(index, ni, sizeof ni);
    }
    if (index[0] >= 8) { // el primer índice sólo tiene 3 bits: su bit alto es siempre 0
        std::swap(a, b);
        for (int& i : index) i = 15 - i;
    }
    BitWriter w;
    w.put(1u << 6, 7);
    for (int c = 0; c < 4; ++c) {
        w.put(uint64_t(a.q[c]), 7);
        w.put(uint64_t(b.q[c]), 7);
    }
    w.put(uint64_t(a.p), 1);
    w.put(uint64_t(b.p), 1);
    for (int i = 0; i < 16; ++i) w.put(uint64_t(index[i]), i ? 4 : 3);
    std::memcpy(out, w.w, 16);
}

std::filesystem::path cacheFile(const std::string& key) {
    const char* xdg = std::getenv("XDG_CACHE_HOME");
    const char* home = std::getenv("HOME");
    if (!xdg && !home) return {};
    return (xdg ? std::filesystem::path(xdg) : std::filesystem::path(home) / ".cache") / "raytracer-dlss" / (key + ".bc7");
}
constexpr uint32_t kMagic = 0x31374342; // "BC71": cambiarlo si cambia el compresor

} // namespace

Bc7Texture compressBc7(const RgbaImage& img, bool srgb) {
    static const std::array<float, 256> toLinear = [] {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i) {
            const float x = float(i) / 255.0f;
            t[size_t(i)] = x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    static const std::array<uint8_t, 4096> toSrgb = [] {
        std::array<uint8_t, 4096> t{};
        for (int i = 0; i < 4096; ++i) {
            const float x = float(i) / 4095.0f;
            t[size_t(i)] = uint8_t(std::lround(255.0f * (x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow(x, 1 / 2.4f) - 0.055f)));
        }
        return t;
    }();
    Bc7Texture out;
    out.width = img.width;
    out.height = img.height;
    std::vector<uint8_t> level = img.pixels;
    uint32_t w = img.width, h = img.height;
    for (;;) {
        const size_t at = out.data.size();
        out.data.resize(at + Bc7Texture::levelBytes(w, h));
        uint8_t* dst = out.data.data() + at;
        for (uint32_t by = 0; by < h; by += 4)
            for (uint32_t bx = 0; bx < w; bx += 4, dst += 16) {
                float px[16][4];
                for (uint32_t i = 0; i < 16; ++i) { // en el borde, se repite el último píxel
                    const uint8_t* s = &level[4 * (size_t(std::min(by + i / 4, h - 1)) * w + std::min(bx + i % 4, w - 1))];
                    for (int c = 0; c < 4; ++c) px[i][c] = float(s[c]);
                }
                encodeBlock(px, dst);
            }
        ++out.mips;
        if (w == 1 && h == 1) break;
        const uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
        std::vector<uint8_t> next(size_t(nw) * nh * 4);
        for (uint32_t y = 0; y < nh; ++y)
            for (uint32_t x = 0; x < nw; ++x) {
                const uint8_t* s[4];
                for (uint32_t k = 0; k < 4; ++k)
                    s[k] = &level[4 * (size_t(std::min(2 * y + k / 2, h - 1)) * w + std::min(2 * x + k % 2, w - 1))];
                uint8_t* d = &next[4 * (size_t(y) * nw + x)];
                for (int c = 0; c < 4; ++c) {
                    if (srgb && c < 3) {
                        const float m = 0.25f * (toLinear[s[0][c]] + toLinear[s[1][c]] + toLinear[s[2][c]] + toLinear[s[3][c]]);
                        d[c] = toSrgb[size_t(m * 4095.0f + 0.5f)];
                    } else {
                        d[c] = uint8_t((s[0][c] + s[1][c] + s[2][c] + s[3][c] + 2) / 4);
                    }
                }
            }
        level.swap(next);
        w = nw;
        h = nh;
    }
    return out;
}

void decodeBc7Alpha(const uint8_t* blocks, uint32_t w, uint32_t h, std::vector<uint8_t>& alpha) {
    alpha.resize(size_t(w) * h);
    for (uint32_t by = 0; by < h; by += 4)
        for (uint32_t bx = 0; bx < w; bx += 4, blocks += 16) {
            uint64_t b[2];
            std::memcpy(b, blocks, 16);
            // Modo 6: 7 bits de modo, RGBA de los dos extremos (7 bits cada uno), sus dos bits compartidos y los índices.
            const int a0 = int(b[0] >> 49 & 127) << 1 | int(b[0] >> 63), a1 = int(b[0] >> 56 & 127) << 1 | int(b[1] & 1);
            uint64_t index = b[1] >> 1;
            for (uint32_t i = 0; i < 16; ++i) {
                const int k = int(index & (i ? 15 : 7));
                index >>= i ? 4 : 3;
                const uint32_t x = bx + i % 4, y = by + i / 4;
                if (x < w && y < h) alpha[size_t(y) * w + x] = uint8_t((a0 * (64 - kWeights[k]) + a1 * kWeights[k] + 32) >> 6);
            }
        }
}

bool loadBc7Cache(const std::string& key, Bc7Texture& out) {
    const std::filesystem::path path = cacheFile(key);
    FILE* f = path.empty() ? nullptr : std::fopen(path.c_str(), "rb");
    if (!f) return false;
    uint32_t head[4];
    bool ok = std::fread(head, 4, 4, f) == 4 && head[0] == kMagic && head[1] && head[2] && head[1] <= 16384 && head[2] <= 16384;
    if (ok) {
        out.width = head[1];
        out.height = head[2];
        size_t bytes = 0;
        out.mips = 0;
        for (uint32_t w = head[1], h = head[2];; w = std::max(1u, w / 2), h = std::max(1u, h / 2)) {
            bytes += Bc7Texture::levelBytes(w, h);
            ++out.mips;
            if (w == 1 && h == 1) break;
        }
        out.data.resize(bytes);
        ok = head[3] == out.mips && std::fread(out.data.data(), 1, bytes, f) == bytes;
    }
    std::fclose(f);
    return ok;
}

void saveBc7Cache(const std::string& key, const Bc7Texture& t) {
    const std::filesystem::path path = cacheFile(key);
    if (path.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    // A un nombre provisional y luego renombrar: si se cierra a medias, no queda un archivo roto.
    const std::filesystem::path tmp = path.string() + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return;
    const uint32_t head[4] = {kMagic, t.width, t.height, t.mips};
    const bool ok = std::fwrite(head, 4, 4, f) == 4 && std::fwrite(t.data.data(), 1, t.data.size(), f) == t.data.size();
    if (std::fclose(f) == 0 && ok) std::filesystem::rename(tmp, path, ec);
    else std::filesystem::remove(tmp, ec);
}
