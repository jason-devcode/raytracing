// Leer el suelo guardado (render/ground_cache.h). Los mismos números que allí.
const int kCacheLevels = 9, kCacheSide = 2048, kCacheTile = 64, kCacheAcross = 32;
const float kCacheFinest = 0.00004;
layout(set = 1, binding = 1, std430) readonly buffer GroundTiles {
    uint tileAt[kCacheLevels * kCacheAcross * kCacheAcross]; // qué baldosa hay en cada hueco
    ivec4 jobs[];
};
layout(set = 1, binding = 2) uniform sampler3D groundHeights;

bool tileReady(ivec2 t, int level) {
    ivec2 s = t & (kCacheAcross - 1);
    return tileAt[(level * kCacheAcross + s.y) * kCacheAcross + s.x] == ((uint(t.x) & 0xFFFFu) | uint(t.y) << 16);
}
bool cachedHeight(vec2 p, int level, out float h) {
    vec2 g = p / (kCacheFinest * float(1 << level));
    h = 0.0;
    if (any(greaterThan(abs(g), vec2(2.0e6)))) return false;
    // El filtro lee el punto y su vecino, que puede caer en la baldosa de al lado.
    ivec2 a = ivec2(floor((g - 0.5) / float(kCacheTile))), b = ivec2(floor((g + 0.5) / float(kCacheTile)));
    if (!tileReady(a, level)) return false;
    if (a != b && !(tileReady(b, level) && tileReady(ivec2(a.x, b.y), level) && tileReady(ivec2(b.x, a.y), level))) return false;
    vec2 uv = (g - floor(g / float(kCacheSide)) * float(kCacheSide)) / float(kCacheSide);
    h = textureLod(groundHeights, vec3(uv, (float(level) + 0.5) / float(kCacheLevels)), 0.0).r;
    return true;
}
