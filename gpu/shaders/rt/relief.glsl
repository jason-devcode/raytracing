// Superficies escaneadas: texturas que no se repiten y relieve recorrido con el rayo. Lo usan la ciudad y el plano de pruebas
// (material.comp). F.roomHi.y dice cuál es el primero de sus materiales.

// ---------------------------------------------------------------- texturas que no se repiten

// La textura se corta en hexágonos y cada uno la lee por un sitio distinto, al azar; donde se tocan se funden tres
// (Heitz y Neyret, 2018; Mikkelsen, 2022). No hay dos metros iguales, y no se ve ninguna cuadrícula.
struct Hexes { vec2 o1, o2, o3; vec3 w; };
vec2 hexOffset(ivec2 v) { uint h = texMix(uint(v.x + 9000) * 73856093u ^ uint(v.y + 9000) * 19349663u); return vec2(float(h & 0xFFFFu), float(h >> 16)) / 65535.0; }
Hexes hexesAt(vec2 uv) {
    vec2 st = uv * 2.2, q = vec2(st.x - 0.57735027 * st.y, 1.15470054 * st.y), f = fract(q);
    ivec2 b = ivec2(floor(q));
    float z = 1.0 - f.x - f.y, up = step(0.0, -z), g = 2.0 * up - 1.0;
    ivec2 u = ivec2(int(up));
    Hexes h;
    h.w = vec3(-z * g, up - f.y * g, up - f.x * g);
    h.o1 = hexOffset(b + u);
    h.o2 = hexOffset(b + ivec2(u.x, 1 - u.x));
    h.o3 = hexOffset(b + ivec2(1 - u.x, u.x));
    h.w = pow(max(h.w, vec3(0.0)), vec3(5.0));
    h.w /= h.w.x + h.w.y + h.w.z;
    return h;
}
vec4 hexTexture(float layer, vec2 uv, vec2 dx, vec2 dy, Hexes h) {
    int i = nonuniformEXT(int(layer));
    vec4 c = vec4(0.0);
    if (h.w.x > 0.02) c += h.w.x * textureGrad(textures[nonuniformEXT(i)], uv + h.o1, dx, dy);
    if (h.w.y > 0.02) c += h.w.y * textureGrad(textures[nonuniformEXT(i)], uv + h.o2, dx, dy);
    if (h.w.z > 0.02) c += h.w.z * textureGrad(textures[nonuniformEXT(i)], uv + h.o3, dx, dy);
    return c / max(c.a, 1e-3);
}
vec3 meanColor(float layer) { return textureLod(textures[nonuniformEXT(int(layer))], vec2(0.5), 14.0).rgb; }
uint hash2(ivec2 c, uint seed) { return texMix(uint(c.x + 4000) * 73856093u ^ uint(c.y + 4000) * 19349663u ^ seed * 83492791u); }

// ---------------------------------------------------------------- relieve
//
// Las superficies escaneadas traen su altura. El rayo no se para en el plano: entra en la textura y avanza hasta chocar con el
// relieve (parallax occlusion mapping, Tatarchuk 2006). Desde ahí se mira hacia el sol, para la sombra que hacen los propios granos,
// y la oclusión de juntas y grietas sale de su mapa. De lejos, cuando el relieve no llega a un píxel, sólo quedan las normales.
struct Relief {
    vec3 color; // sin tinte
    float light; // lo clara que es frente a su media: 1 = igual
    vec2 tilt;   // normal en el plano de la superficie
    float rough, ao, height, sun;
};
bool roughLook = false; // un rebote difuso: basta con el color medio
bool sharpLook = false; // ... salvo que venga de algo casi pulido
bool closeLook = false; // lo primero que ve la cámara: merece el relieve entero
float reliefHeight(float layer, vec2 uv, float lod, Hexes h, bool hexed) {
    int i = int(layer);
    float v = 0.0;
    if (!hexed) v = textureLod(textures[nonuniformEXT(i)], uv, lod).r;
    else {
        if (h.w.x > 0.05) v += h.w.x * textureLod(textures[nonuniformEXT(i)], uv + h.o1, lod).r;
        if (h.w.y > 0.05) v += h.w.y * textureLod(textures[nonuniformEXT(i)], uv + h.o2, lod).r;
        if (h.w.z > 0.05) v += h.w.z * textureLod(textures[nonuniformEXT(i)], uv + h.o3, lod).r;
    }
    return sqrt(max(v, 0.0)); // (se leyó como color sRGB)
}
// p: metros sobre la superficie, con ejes T y B; size: lo que mide la textura; depth: cuánto hay de lo más hondo a lo más alto.
Relief reliefAt(int set, vec2 p, float size, bool hexed, float depth, vec3 rd, vec3 T, vec3 B, vec3 N, float cone) {
    Material m = materials[int(F.roomHi.y) + set];
    Relief r;
    vec2 uv = p / size;
    Hexes h = hexesAt(uv);
    vec3 v = vec3(dot(rd, T), dot(rd, B), min(dot(rd, N), -0.02));
    float slant = clamp(-v.z, 0.0, 1.0), px = cone / size;
    // Huella del píxel sobre la superficie: estrecha de lado y larga hacia donde se mira.
    vec2 f = length(v.xy) > 1e-4 ? normalize(v.xy) : vec2(1, 0), dx = vec2(-f.y, f.x) * px, dy = f * px / max(slant, 0.08);
    float lod = log2(max(px / sqrt(max(slant, 0.1)) * 2048.0, 1.0)), near = closeLook ? clamp(1.6 - cone * 170.0, 0.0, 1.0) : 0.0;
    r.sun = 1.0;
    if (near > 0.0) {
        vec2 way = v.xy / max(slant, 0.16) * depth * near / size; // lo que se desplaza al bajar del todo
        const int kSteps = 12;
        float k = 0.0, before = 0.0, last = 1.0, at = 0.0;
        for (int i = 1; i <= kSteps; ++i) {
            k = float(i) / float(kSteps);
            at = reliefHeight(m.pbr.w, uv + way * k, lod, h, hexed);
            if (at >= 1.0 - k) break;
            last = at;
            before = k;
        }
        float a = (1.0 - before) - last, b = at - (1.0 - k); // entre los dos últimos pasos, en línea recta
        k = mix(before, k, clamp(a / max(a + b, 1e-4), 0.0, 1.0));
        uv += way * k;
        vec3 L = F.sunTime.xyz;
        vec3 l = vec3(dot(L, T), dot(L, B), dot(L, N));
        if (l.z > 0.02 && F.sunColor.r > 0.0) {
            vec2 rise = l.xy / max(l.z, 0.12) * depth * near / size;
            float base = 1.0 - k, cover = 0.0;
            for (int i = 1; i <= 7; ++i) {
                float q = float(i) / 7.0 * (1.0 - base + 0.02), up = base + q;
                cover = max(cover, (reliefHeight(m.pbr.w, uv + rise * q, lod, h, hexed) - up - 0.015) * (1.4 - 0.6 * q));
            }
            r.sun = clamp(1.0 - cover * 14.0 * near, 0.0, 1.0);
        }
        r.height = 1.0 - k;
    } else {
        r.height = reliefHeight(m.pbr.w, uv, lod + 1.0, h, hexed);
    }
    vec3 arm, n;
    if (hexed) {
        r.color = hexTexture(m.kdLayer.w, uv, dx, dy, h).rgb;
        arm = hexTexture(m.pbr.z, uv, dx, dy, h).rgb;
        n = hexTexture(m.params.y, uv, dx, dy, h).rgb;
    } else {
        r.color = textureGrad(textures[nonuniformEXT(int(m.kdLayer.w))], uv, dx, dy).rgb;
        arm = textureGrad(textures[nonuniformEXT(int(m.pbr.z))], uv, dx, dy).rgb;
        n = textureGrad(textures[nonuniformEXT(int(m.params.y))], uv, dx, dy).rgb;
    }
    n = n * 2.0 - 1.0;
    r.tilt = F.lightInfo.y != 0 ? n.xy / max(n.z, 0.35) : vec2(0.0);
    r.light = luma(r.color) / max(luma(meanColor(m.kdLayer.w)), 1e-3);
    r.rough = arm.g;
    r.ao = arm.r * mix(0.45, 1.0, smoothstep(0.0, 0.55, r.height));
    return r;
}
