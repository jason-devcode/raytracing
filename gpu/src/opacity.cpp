#include "opacity.h"

#include <algorithm>
#include <cmath>
#include <cstring>

// ---------------------------------------------------------------- el alfa en bits

namespace {
// El corte es 0.5. Un pequeño margen para lo que redondea la tarjeta al filtrar.
constexpr int kSure = 131, kNever = 124;

inline uint64_t lowBits(uint32_t n) { return n >= 64 ? ~0ull : (1ull << n) - 1; }
inline int wrap(int x, int n) {
    if ((n & (n - 1)) == 0) return x & (n - 1); // casi todas son potencia de dos: sin dividir
    x %= n;
    return x < 0 ? x + n : x;
}
} // namespace

AlphaBits::AlphaBits(uint32_t width, uint32_t height, const uint8_t* alpha) : w(width), h(height), stride((width + 63) / 64) {
    surely.assign(size_t(stride) * h, 0);
    maybe.assign(size_t(stride) * h, 0);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            const int a = alpha[size_t(y) * w + x];
            const size_t at = size_t(y) * stride + (x >> 6);
            surely[at] |= uint64_t(a >= kSure) << (x & 63);
            maybe[at] |= uint64_t(a > kNever) << (x & 63);
        }
}

// all: ¿están todos encendidos? Si no: ¿hay alguno?
bool AlphaBits::row(const std::vector<uint64_t>& bits, uint32_t y, uint32_t x, uint32_t n, bool all) const {
    const uint64_t* line = &bits[size_t(y) * stride];
    while (n) {
        const uint32_t bit = x & 63, take = std::min(n, 64 - bit);
        const uint64_t mask = lowBits(take) << bit, got = line[x >> 6] & mask;
        if (all ? got != mask : got != 0) return !all;
        x += take;
        n -= take;
    }
    return all;
}

AlphaBits::State AlphaBits::region(int x0, int y0, int x1, int y1) const {
    const uint32_t nx = std::min(uint32_t(x1 - x0 + 1), w), ny = std::min(uint32_t(y1 - y0 + 1), h);
    const uint32_t x = uint32_t(wrap(x0, int(w))), first = std::min(nx, w - x), rest = nx - first; // si se sale, sigue por el principio
    bool all = true, any = false;
    for (uint32_t k = 0; k < ny; ++k) {
        const uint32_t y = uint32_t(wrap(y0 + int(k), int(h)));
        if (all) all = row(surely, y, x, first, true) && (!rest || row(surely, y, 0, rest, true));
        if (!any) any = row(maybe, y, x, first, false) || (rest && row(maybe, y, 0, rest, false));
        if (!all && any) return Unknown;
    }
    return all ? Solid : any ? Unknown : Empty;
}

AlphaBits::State AlphaBits::sample(float u0, float v0, float u1, float v1) const {
    constexpr float kSlack = 0.02f; // la posición dentro del téxel tiene 8 bits
    const float W = float(w), H = float(h);
    return region(int(std::floor(u0 * W - 0.5f - kSlack)), int(std::floor(v0 * H - 0.5f - kSlack)), int(std::floor(u1 * W - 0.5f + kSlack)) + 1,
                  int(std::floor(v1 * H - 0.5f + kSlack)) + 1);
}

AlphaLevels::AlphaLevels(const Bc7Texture& t) {
    std::vector<uint8_t> alpha;
    size_t at = 0;
    for (uint32_t m = 0; m < 2; ++m) {
        const uint32_t k = std::min(m, t.mips - 1), w = std::max(1u, t.width >> k), h = std::max(1u, t.height >> k);
        if (k < m) {
            level[m] = level[m - 1];
            break;
        }
        decodeBc7Alpha(t.data.data() + at, w, h, alpha);
        level[m] = AlphaBits(w, h, alpha.data());
        at += Bc7Texture::levelBytes(w, h);
    }
}

AlphaLevels::AlphaLevels(const RgbaImage& img) {
    std::vector<uint8_t> a(size_t(img.width) * img.height);
    for (size_t i = 0; i < a.size(); ++i) a[i] = img.pixels[4 * i + 3];
    level[0] = AlphaBits(img.width, img.height, a.data());
    const uint32_t w = std::max(1u, img.width / 2), h = std::max(1u, img.height / 2);
    std::vector<uint8_t> b(size_t(w) * h);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            uint32_t s = 2;
            for (uint32_t k = 0; k < 4; ++k) s += a[size_t(std::min(2 * y + k / 2, img.height - 1)) * img.width + std::min(2 * x + k % 2, img.width - 1)];
            b[size_t(y) * w + x] = uint8_t(s / 4);
        }
    level[1] = AlphaBits(w, h, b.data());
}

AlphaBits::State triangleOpacity(const float uv[6], const AlphaLevels& alpha) {
    const auto [u0, u1] = std::minmax({uv[0], uv[2], uv[4]});
    const auto [v0, v1] = std::minmax({uv[1], uv[3], uv[5]});
    const AlphaBits::State s = alpha.level[0].sample(u0, v0, u1, v1);
    return s != AlphaBits::Unknown && alpha.level[1].sample(u0, v0, u1, v1) == s ? s : AlphaBits::Unknown;
}
