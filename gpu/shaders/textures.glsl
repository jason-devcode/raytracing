// Texturas procedurales de las esferas y teteras: traducción a GLSL de src/textures.h,
// con el mismo hash, los mismos seis tipos y el mismo filtrado con el ray cone, así que
// cada objeto tiene la misma textura que en la versión CPU.

uint texMix(uint h) {
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
    return h;
}
float texRnd(uint seed, uint k) { return float(texMix(seed + k * 0x9e3779b9u) >> 8) * (1.0 / 16777216.0); }

// Onda cuadrada promediada sobre [x - w/2, x + w/2] (integral exacta).
float squareFiltered(float x, float w) {
    if (w < 1e-4) return fract(x) < 0.5 ? 1.0 : 0.0;
    if (w > 4.0) return 0.5;
    float a = x - 0.5 * w, b = x + 0.5 * w;
    float Ia = floor(a) * 0.5 + min(fract(a), 0.5), Ib = floor(b) * 0.5 + min(fract(b), 0.5);
    return (Ib - Ia) / w;
}

float hash3(ivec3 c) {
    uint h = uint(c.x) * 0x8da6b343u ^ uint(c.y) * 0xd8163841u ^ uint(c.z) * 0xcb1ab31fu;
    return float(texMix(h) >> 8) * (1.0 / 16777216.0);
}
float valueNoise(vec3 p) {
    ivec3 i = ivec3(floor(p));
    vec3 f = p - vec3(i);
    f = f * f * (3.0 - 2.0 * f);
    float x00 = mix(hash3(i), hash3(i + ivec3(1, 0, 0)), f.x);
    float x10 = mix(hash3(i + ivec3(0, 1, 0)), hash3(i + ivec3(1, 1, 0)), f.x);
    float x01 = mix(hash3(i + ivec3(0, 0, 1)), hash3(i + ivec3(1, 0, 1)), f.x);
    float x11 = mix(hash3(i + ivec3(0, 1, 1)), hash3(i + ivec3(1, 1, 1)), f.x);
    return mix(mix(x00, x10, f.y), mix(x01, x11, f.y), f.z);
}
// Ruido fractal: sólo las octavas más gruesas que la huella del píxel.
float fbm(vec3 p, float footprint) {
    float sum = 0.0, amp = 0.5, norm = 0.0;
    for (int o = 0; o < 5; ++o) {
        if (footprint > 0.5) break;
        sum += amp * valueNoise(p);
        norm += amp;
        p *= 2.03;
        footprint *= 2.03;
        amp *= 0.5;
    }
    return norm > 0.0 ? sum / norm : 0.5;
}

// Paleta de pigmentos naturales (h en [0, 1) elige uno), igual que naturalColor() de la CPU:
// terracota, ocre, oliva, salvia, azul marino, verde azulado, burdeos, crema, pizarra, óxido.
const vec3 kNaturalPalette[10] = vec3[10](vec3(0.55, 0.20, 0.10), vec3(0.65, 0.45, 0.12), vec3(0.30, 0.36, 0.12),
                                          vec3(0.38, 0.48, 0.36), vec3(0.08, 0.14, 0.32), vec3(0.06, 0.30, 0.32),
                                          vec3(0.38, 0.06, 0.10), vec3(0.80, 0.74, 0.60), vec3(0.28, 0.32, 0.38),
                                          vec3(0.60, 0.28, 0.12));
vec3 naturalColor(float h) { return kNaturalPalette[min(9, int(fract(h) * 10.0))]; }

// uvDir: dirección (desde el centro del objeto, en su espacio) que se proyecta sobre la
// textura esférica. n: normal del impacto. Modifica albedo y reflectividad.
void applyTexture(uint seed, vec3 uvDir, vec3 n, vec3 rd, float coneWidth, float radius, inout vec3 albedo,
                  inout float refl) {
    float a = texRnd(seed, 1u) * 6.2831853, b = acos(1.0 - 2.0 * texRnd(seed, 2u));
    vec3 pole = vec3(sin(b) * cos(a), cos(b), sin(b) * sin(a));
    vec3 e1 = normalize(cross(abs(pole.y) < 0.9 ? vec3(0, 1, 0) : vec3(1, 0, 0), pole));
    vec3 e2 = cross(pole, e1);
    vec3 p = vec3(dot(uvDir, e1), dot(uvDir, pole), dot(uvDir, e2));

    // Acotado: por redondeo p.y puede pasar de 1 y la raíz daría NaN (el fallo de la CPU).
    float py = clamp(p.y, -1.0, 1.0);
    float sinLat = sqrt(max(0.0, 1.0 - py * py));
    float u = atan(p.z, p.x) * 0.15915494 + 0.5;
    float v = acos(py) * 0.31830989;

    float graze = max(abs(dot(rd, n)), 0.15);
    float w = coneWidth / (radius * graze);
    float dv = w * 0.31830989;
    float du = w * 0.15915494 / max(sinLat, 0.05);

    vec3 c1 = albedo, c2;
    float pick = texRnd(seed, 3u);
    if (pick < 0.35) c2 = vec3(0.92, 0.92, 0.9);
    else if (pick < 0.6) c2 = vec3(0.08, 0.08, 0.1);
    else c2 = naturalColor(texRnd(seed, 4u));

    float m = 0.0;
    uint kind = texMix(seed ^ 0xabcdu) % 6u;
    if (kind == 0u) { // franjas de latitud
        float k = 3.0 + floor(texRnd(seed, 5u) * 6.0);
        m = squareFiltered(v * k, dv * k);
    } else if (kind == 1u) { // gajos de balón de playa
        float k = 2.0 + floor(texRnd(seed, 5u) * 5.0);
        m = squareFiltered(u * k, du * k);
    } else if (kind == 2u) { // tablero
        float nu = 4.0 + 2.0 * floor(texRnd(seed, 5u) * 5.0), nv = nu * 0.5;
        float s1 = squareFiltered(u * nu, du * nu), s2 = squareFiltered(v * nv, dv * nv);
        m = s1 + s2 - 2.0 * s1 * s2;
    } else if (kind == 3u) { // lunares
        float nu = 8.0 + floor(texRnd(seed, 5u) * 8.0), nv = nu * 0.5;
        float s = max(sinLat, 0.05);
        float cu = (fract(u * nu) - 0.5) / nu * s * 2.0, cv = (fract(v * nv) - 0.5) / nv;
        float d = sqrt(cu * cu + cv * cv) * nv;
        float edge = max(dv * nv, 0.02);
        m = 1.0 - smoothstep(0.28 - edge, 0.28 + edge, d);
        m = mix(m, 0.28 * 0.28 * 3.14159, clamp(dv * nv - 0.5, 0.0, 1.0));
    } else if (kind == 4u) { // mármol
        float f = 2.0 + 3.0 * texRnd(seed, 5u);
        vec3 q = p * f + vec3(texRnd(seed, 6u), texRnd(seed, 7u), texRnd(seed, 8u)) * 10.0;
        float turb = fbm(q, w * f);
        float stripe = 0.5 + 0.5 * sin(p.x * f * 3.0 + turb * 6.0);
        m = mix(0.5, stripe * stripe, clamp(1.0 - w * f * 2.0, 0.0, 1.0));
    } else { // planeta gaseoso
        vec3 q = p * 3.0 + vec3(texRnd(seed, 6u), 0.0, texRnd(seed, 7u)) * 10.0;
        float turb = fbm(q, w * 3.0);
        float bands = 0.5 + 0.5 * sin((v + 0.12 * (turb - 0.5)) * 3.14159 * (5.0 + 4.0 * texRnd(seed, 5u)));
        m = mix(0.5, bands, clamp(1.0 - w * 4.0, 0.0, 1.0));
    }
    albedo = mix(c1, c2, m);
    if (refl > 0.5) refl = mix(refl, 0.08, m); // espejos: cromo y pintura
}
