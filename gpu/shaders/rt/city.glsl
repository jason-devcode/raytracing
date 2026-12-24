// La ciudad: superficies que no caben en una textura. Habitaciones tras las ventanas, muros cortina, asfalto con charcos,
// suelos en metros del mundo, el mar de la playa y las farolas repartidas en una rejilla.
// Lo incluye interior.glsl en la variante raytrace_city (RT_CITY).

// ---------------------------------------------------------------- farolas (city_lights.cpp)

const int kLampCells = 52, kLampsPerCell = 9;
const float kLampCell = 16.0;
int lampBase = 0;
int lampCount(vec3 p) {
    ivec2 c = ivec2(floor((p.xz - F.roomLo.xz) / kLampCell));
    if (any(lessThan(c, ivec2(0))) || any(greaterThanEqual(c, ivec2(kLampCells)))) return 0;
    lampBase = (c.y * kLampCells + c.x) * (1 + kLampsPerCell);
    return int(lightGrid[lampBase]);
}
int lampAt(int i) { return int(lightGrid[lampBase + 1 + i]); }

// ---------------------------------------------------------------- habitaciones

vec3 cityAmbient() { return physicalSky() ? F.airAmbient.rgb * F.airSunColor.w : vec3(0.7, 0.9, 1.2); }
bool cityNight() { return F.roomLo.w > 0.5; }

// Lo que hay detrás de un cristal, sin geometría: se sigue el rayo dentro de una caja del tamaño de la habitación (interior
// mapping, van Dongen 2008). q: por dónde entra, en metros; size: ancho, alto y fondo.
vec3 roomBehind(vec3 q, vec3 d, vec3 size, uint seed, bool shop, bool lit) {
    vec3 t3 = mix(-q / d, (size - q) / d, greaterThan(d, vec3(0.0)));
    float t = min(t3.x, min(t3.y, t3.z));
    vec3 h = q + d * t;
    vec3 wall = mix(vec3(0.62, 0.58, 0.50), mix(vec3(0.42, 0.50, 0.52), vec3(0.60, 0.46, 0.36), texRnd(seed, 2u)), texRnd(seed, 1u) * 0.7);
    vec3 c = wall;
    if (t == t3.y) c = d.y > 0.0 ? vec3(0.70) : mix(vec3(0.22, 0.13, 0.07), vec3(0.35, 0.34, 0.32), step(0.6, texRnd(seed, 3u)));
    else if (t == t3.z) { // al fondo: un cuadro y una puerta
        vec2 e = abs(h.xy - vec2(size.x * (0.3 + 0.4 * texRnd(seed, 4u)), 1.6)) - vec2(0.45, 0.32) * (0.7 + 0.7 * texRnd(seed, 5u));
        if (max(e.x, e.y) < 0.0) c = naturalColor(texRnd(seed, 6u)) * 0.6;
        float door = abs(h.x - size.x * (texRnd(seed, 7u) > 0.5 ? 0.86 : 0.14));
        if (door < 0.42 && h.y < 2.1) c = vec3(0.16, 0.10, 0.06);
    }
    // Muebles, como siluetas en dos planos de profundidad.
    for (int k = 0; k < (shop ? 3 : 2); ++k) {
        float z = size.z * (shop ? 0.22 + 0.25 * float(k) : 0.38 + 0.34 * float(k)), tz = (z - q.z) / d.z;
        if (tz <= 0.0 || tz >= t) continue;
        vec3 p = q + d * tz;
        float w = shop ? 1.25 : 1.15, id = floor(p.x / w), r = texRnd(seed + uint(int(id) + 40) * 7u, uint(20 + k));
        float top = shop ? 0.7 + 0.8 * r : (r < 0.35 ? 0.0 : r < 0.8 ? 0.85 : 1.9);
        float x = fract(p.x / w);
        if (p.y < top && x > 0.06 && x < 0.94) {
            t = tz;
            h = p;
            c = mix(vec3(0.17, 0.12, 0.08), vec3(0.30, 0.29, 0.28), texRnd(seed + uint(int(id) + 40), uint(30 + k)));
            if (shop) { // baldas con género: cientos de cosas pequeñas
                float shelf = fract(p.y / 0.36);
                vec2 item = vec2(floor(p.x / 0.085), floor(p.y / 0.36));
                float r2 = hash3(ivec3(ivec2(item), int(seed & 1023u) + k));
                vec3 goods = mix(vec3(0.42, 0.40, 0.37), naturalColor(fract(r2 * 7.0)), 0.40) * (0.35 + 0.55 * fract(r2 * 31.0));
                c = shelf < 0.09 ? vec3(0.34, 0.33, 0.31) : shelf < 0.45 + 0.42 * fract(r2 * 13.0) && fract(p.x / 0.085) > 0.10 ? goods : c * 0.45;
            }
            break;
        }
    }
    vec3 L = cityAmbient() * 0.30 * exp(-h.z / (0.40 * size.z)); // la luz de la calle que entra
    if (lit) {
        float kindOfLight = texRnd(seed, 9u);
        vec3 tone = shop ? mix(vec3(1.0, 0.80, 0.58), vec3(0.95, 0.98, 1.0), step(0.6, kindOfLight)) : kindOfLight < 0.72 ? vec3(1.0, 0.64, 0.34) : kindOfLight < 0.92 ? vec3(1.0, 0.86, 0.70) : vec3(0.35, 0.50, 1.0);
        vec3 lamp = vec3(0.5 * size.x, size.y - 0.35, 0.5 * size.z), v = h - lamp;
        float power = (shop ? 3.2 : 4.5) * (cityNight() ? 1.7 : 0.35) * (0.45 + 0.9 * texRnd(seed, 10u));
        L += tone * power * (0.16 + 1.0 / (0.9 + dot(v, v)));
    }
    return c * L;
}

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

// Piezas a matajunta (ladrillo, bloque, baldosa). id: cuál es; edge: cuánto de junta hay; tilt: hacia dónde cae el canto.
void masonry(vec2 p, vec2 size, float joint, float shift, float px, uint seed, out uint id, out float edge, out vec2 tilt) {
    float row = floor(p.y / size.y);
    vec2 q = vec2(p.x / size.x + shift * mod(row, 2.0), p.y / size.y), c = floor(q), d = (abs(fract(q) - 0.5) - 0.5) * -size; // distancia a cada canto
    id = hash2(ivec2(c), seed);
    float near = min(d.x, d.y), blur = max(px, 0.0012);
    edge = 1.0 - smoothstep(0.5 * joint - blur, 0.5 * joint + blur, near);
    edge = mix(edge, joint * (1.0 / size.x + 1.0 / size.y), clamp(px / size.y * 1.6 - 0.4, 0.0, 1.0)); // de lejos, la media
    vec2 s = sign(fract(q) - 0.5);
    float bevel = (1.0 - smoothstep(0.5 * joint, 0.5 * joint + 0.006, near)) * clamp(1.0 - px * 120.0, 0.0, 1.0);
    tilt = (d.x < d.y ? vec2(s.x, 0.0) : vec2(0.0, s.y)) * bevel;
}

// ---------------------------------------------------------------- suelos

void cityGround(inout Surface s, inout vec3 base, Hit h, Material m, vec3 rd, float cone, vec3 ng) {
    const int what = int(m.baseV.w);
    if (roughLook) {
        const vec3 kMean[7] = vec3[7](vec3(0.23, 0.215, 0.195), vec3(0.33, 0.30, 0.27), vec3(0.52, 0.46, 0.38), vec3(0.115, 0.108, 0.045), vec3(0.34, 0.30, 0.25), vec3(0.24), vec3(0.34));
        base = what == 20 ? vec3(0.45) : kMean[min(what, 6)];
        s.rough = 0.9;
        return;
    }
    vec2 p = h.pos.xz;
    uint seed = objs[h.obj].info.y;
    float cosine = max(abs(dot(rd, ng)), 0.03);
    vec2 f = normalize(rd.xz + vec2(1e-6, 0.0)), across = vec2(-f.y, f.x) * cone, along = f * cone / cosine;
    float wide = cone / sqrt(cosine);
    s.rough = 0.85;
    base = m.kdLayer.rgb;
    vec3 bump = vec3(0.0, 1.0, 0.0);
    // La acera: cada manzana, la suya. Losas de hormigón de 1.5 m, de 1.2, baldosa o ladrillo.
    int style = what == 1 ? int(hash3(ivec3(int(floor(p.x / 97.0)), 3, int(floor(p.y / 131.0)))) * 4.0) : what == 6 ? 0 : -1;
    float lift = 0.5;
    if (abs(ng.y) > 0.5 && what != 20) {
        vec3 T = vec3(1, 0, 0), B = vec3(0, 0, -1);
        vec2 q = vec2(p.x, -p.y);
        Relief r;
        if (what == 2) { // arena
            const float size = 2.4;
            vec2 uv = q / size, dx = vec2(across.x, -across.y) / size, dy = vec2(along.x, -along.y) / size;
            Hexes x = hexesAt(uv);
            base *= hexTexture(m.kdLayer.w, uv, dx, dy, x).rgb;
            s.rough = hexTexture(m.pbr.z, uv, dx, dy, x).g;
            bump = hexTexture(m.params.y, uv, dx, dy, x).xzy * 2.0 - 1.0;
            bump = vec3(bump.x * 1.5, max(bump.y, 0.25), -bump.z * 1.5);
        } else {
            // Qué superficie es: su juego de texturas, lo que mide, si se puede cortar en hexágonos y cuánto relieve tiene.
            int set = 3;
            float size = 2.0, depth = 0.008;
            bool cut = true;
            if (what == 0) { set = texRnd(seed, 6u) < 0.70 ? 14 : 1; size = set == 14 ? 3.0 : 2.0; depth = set == 14 ? 0.030 : 0.018; }
            else if (what == 5) { set = 1; size = 2.3; depth = 0.02; } // azotea: lámina con gravilla
            else if (what == 3) { set = valueNoise(vec3(p / 3.7, 81.0)) + 0.3 * (valueNoise(vec3(p * 1.9, 82.0)) - 0.5) < 0.56 ? 18 : 19; size = set == 18 ? 1.9 : 2.3; depth = 0.035; }
            else if (what == 4) { // paneles de árido lavado entre bandas de hormigón
                bool band = fract(p.y / 4.3) < 0.105 || fract(p.x / 5.46) < 0.09;
                set = band ? 3 : 16;
                size = band ? 2.0 : 1.9;
                depth = band ? 0.006 : 0.016;
            }
            else if (style == 2) { set = 4; size = 1.8; depth = 0.020; cut = false; }
            else if (style == 3) { set = 5; size = 1.8; depth = 0.018; cut = false; }
            // Donde el firme se ha levantado asoma la capa de debajo.
            float broken = what == 0 ? smoothstep(0.585, 0.625, fbm(vec3(p * 0.33, 61.0), wide * 0.33)) : 0.0;
            for (int pass = 0; pass < (broken > 0.0 ? 2 : 1); ++pass) {
                Relief d = reliefAt(pass == 0 ? set : 0, q, pass == 0 ? size : 2.2, cut, pass == 0 ? depth : 0.035, rd, T, B, vec3(0, 1, 0), cone);
                if (pass == 0) { r = d; continue; }
                r.light = mix(r.light, d.light * 0.72, broken);
                r.tilt = mix(r.tilt, d.tilt * 1.3, broken);
                r.rough = mix(r.rough, d.rough, broken);
                r.ao = mix(r.ao, d.ao * 0.85, broken);
                r.sun = mix(r.sun, d.sun, broken);
                r.height = mix(r.height, d.height * 0.5, broken);
                float lip = broken * (1.0 - broken) * 4.0; // el escalón
                r.ao *= 1.0 - 0.55 * lip;
                r.light *= 1.0 - 0.35 * lip;
            }
            if (what == 0) {
                // Piel de cocodrilo: el firme fatigado se parte en trozos de un palmo, sobre todo en las rodadas.
                float tired = 0.62 * smoothstep(0.61, 0.69, fbm(vec3(p * 0.21, 71.0), 0.0) + 0.05 * (r.height - 0.5)) * clamp(1.0 - wide * 40.0, 0.0, 1.0);
                if (tired > 0.0) {
                    vec2 g = p * 8.5 + 1.5 * (vec2(valueNoise(vec3(p * 5.0, 1.0)), valueNoise(vec3(p * 5.0, 9.0))) - 0.5), c = floor(g), f = fract(g);
                    float d1 = 8.0, d2 = 8.0;
                    vec2 v1 = vec2(0.0), v2 = vec2(0.0);
                    for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
                        vec2 o = vec2(x, y) + hexOffset(ivec2(c) + ivec2(x, y)) - f;
                        float d = dot(o, o);
                        if (d < d1) { d2 = d1; v2 = v1; d1 = d; v1 = o; } else if (d < d2) { d2 = d; v2 = o; }
                    }
                    float gap = dot(0.5 * (v1 + v2), normalize(v2 - v1 + vec2(1e-5))) / 8.5, w = 0.0040 * valueNoise(vec3(p * 2.3, 33.0)) * valueNoise(vec3(p * 9.0, 34.0)) + wide * 0.35, open = (1.0 - smoothstep(w, w + 0.006 + wide, gap)) * tired;
                    r.light *= 1.0 - 0.78 * open;
                    r.ao *= 1.0 - 0.75 * open;
                    r.sun *= 1.0 - 0.8 * open;
                    vec2 fall = normalize(v2 - v1 + vec2(1e-5)) * (1.0 - smoothstep(w, w + 0.012, gap)) * tired;
                    r.tilt += vec2(fall.x, -fall.y) * 0.35 + (hexOffset(ivec2(c + 40.0)) - 0.5) * 0.05 * tired;
                    r.height *= 1.0 - open;
                }
                // El árido: piedrecitas claras y oscuras asomando del betún gastado.
                float seen = clamp(1.0 - wide * 55.0, 0.0, 1.0);
                float stone = valueNoise(vec3(p * 95.0, 3.0)), pebble = valueNoise(vec3(p * 47.0, 8.0));
                base = vec3(0.235, 0.222, 0.202) * mix(1.0, r.light, 0.95);
                base *= mix(1.0, (0.62 + 0.80 * smoothstep(0.35, 0.75, stone)) * (0.80 + 0.42 * smoothstep(0.3, 0.7, pebble)), seen * 0.9);
                r.tilt += (vec2(stone, valueNoise(vec3(p * 95.0 + 17.0, 3.0))) - 0.5) * 0.55 * seen;
                // Marcas de goma: frenadas y giros, en tiras largas.
                vec2 along_ = h.albedo.z < 0.5 ? p : p.yx;
                float skid = valueNoise(vec3(along_.x * 5.5, along_.y * 0.13, 51.0)) * smoothstep(0.45, 0.7, valueNoise(vec3(along_ * vec2(0.5, 0.06), 52.0)));
                base *= 1.0 - 0.34 * smoothstep(0.38, 0.62, skid);
            } else if (what == 5) base = vec3(0.27, 0.265, 0.25) * r.light;
            else if (what == 4) base = set == 3 ? vec3(0.46, 0.44, 0.405) * r.light : mix(vec3(luma(r.color)), r.color, 0.8) * vec3(1.45, 1.36, 1.24);
            else if (what == 3) { // más paja que verde, como en Florida: pisado, con calvas
                float dry = smoothstep(0.35, 0.75, 0.6 * valueNoise(vec3(p / 5.1, 12.0)) + 0.4 * fbm(vec3(p * 0.8, 13.0), wide * 0.8));
                vec3 grass = mix(vec3(0.092, 0.098, 0.034), vec3(0.205, 0.175, 0.082), dry);
                base = set == 18 ? mix(grass * r.light, mix(vec3(luma(r.color)), r.color, 0.7), 0.30) : mix(grass * 1.15, vec3(0.27, 0.225, 0.15), 0.45) * r.light;
            }
            else if (style == 2) base = mix(vec3(luma(r.color)), r.color, 0.30) * mix(vec3(1.10, 1.08, 1.04), vec3(1.0, 0.92, 0.85), texRnd(seed, 7u));
            else if (style == 3) base = r.color * mix(vec3(1.35, 1.25, 1.15), vec3(1.7, 1.75, 1.6), texRnd(seed, 7u));
            else base = vec3(0.40, 0.385, 0.355) * mix(1.0, r.light, 0.85); // hormigón barrido con escoba
            s.rough = r.rough;
            s.ao = r.ao;
            s.sunlit = r.sun;
            lift = r.height;
            bump = vec3(r.tilt.x, what == 0 ? 0.36 : 0.42, -r.tilt.y);
        }
    }
    if (what == 6) { // bordillo y canaleta: juntas cada tres metros, y negro de neumático en la tabica
        base *= mix(0.75, 1.15, fbm(h.pos * vec3(2.2, 2.2, 2.2), wide * 2.2));
        float face = 1.0 - smoothstep(0.25, 0.8, ng.y);
        base *= 1.0 - 0.45 * face * smoothstep(0.35, 0.7, fbm(vec3(p * 0.8, h.pos.y * 9.0), wide));
        base *= mix(1.0, 0.55, smoothstep(0.03, -0.015, h.pos.y) * smoothstep(0.3, 0.7, fbm(vec3(p * 0.6, 19.0), wide))); // lo que arrastra el agua
        float j = min(abs(fract(p.x / 3.05) - 0.5), abs(fract(p.y / 3.05) - 0.5)) * 3.05;
        base *= 1.0 - 0.6 * (1.0 - smoothstep(0.004, 0.009 + wide, j)) * clamp(1.0 - wide * 40.0, 0.0, 1.0);
    }
    // Manchas y desgaste, de decenas de centímetros a decenas de metros.
    float stains = fbm(vec3(p * 0.45, 5.0), wide * 0.45), fine = fbm(vec3(p * 3.1, 9.0), wide * 3.1), broad = valueNoise(vec3(p / 23.0, 31.0));
    base *= (what == 2 ? mix(0.90, 1.08, stains) : what == 0 ? mix(0.84, 1.10, stains) : mix(0.74, 1.18, stains)) * mix(0.90, 1.08, fine) * mix(0.90, 1.08, broad);
    if (what == 2) base = mix(vec3(luma(base)), base, 0.62); // arena de coral, casi blanca
    if (what == 1 && style < 2) {
        const vec2 kSlab[4] = vec2[4](vec2(1.52, 1.52), vec2(1.22, 0.92), vec2(0.42, 0.42), vec2(0.21, 0.105));
        uint id;
        float edge;
        vec2 tilt;
        masonry(p, kSlab[style], style < 2 ? 0.014 : style == 2 ? 0.007 : 0.005, style == 3 ? 0.5 : 0.0, wide, seed, id, edge, tilt);
        float tone = texRnd(id, 1u), fade = clamp(1.0 - wide / kSlab[style].y * 0.7, 0.0, 1.0);
        base *= mix(1.0, tone > 0.93 ? 1.32 : tone < 0.06 ? 0.72 : mix(0.90, 1.08, fract(tone * 7.0)), fade); // alguna losa nueva, alguna muy vieja
        base *= mix(1.0, 0.42, edge);
        s.ao *= 1.0 - 0.6 * edge;
        bump.xz += tilt * 1.1 + (vec2(texRnd(id, 8u), texRnd(id, 9u)) - 0.5) * 0.035 * fade; // cada losa ha asentado a su manera
        // Losas rajadas.
        if (style < 2 && texRnd(id, 3u) < 0.16) {
            float crack = abs(valueNoise(vec3(p * 2.4, float(id & 255u))) - 0.5 + 0.10 * (valueNoise(vec3(p * 11.0, 3.0)) - 0.5)) / 2.4;
            { float c = (1.0 - smoothstep(0.002, 0.007 + wide, crack)) * clamp(1.0 - wide * 30.0, 0.0, 1.0); base *= 1.0 - 0.65 * c; s.ao *= 1.0 - 0.6 * c; }
        }
        // Chicles pisados.
        vec2 g = p * 2.3, gc = floor(g);
        uint gum = hash2(ivec2(gc), 91u);
        float gd = length(fract(g) - 0.25 - 0.5 * vec2(texRnd(gum, 1u), texRnd(gum, 2u))) / 2.3;
        if (texRnd(gum, 3u) < 0.42) base *= 1.0 - 0.55 * (1.0 - smoothstep(0.012, 0.018 + wide, gd)) * clamp(1.0 - wide * 40.0, 0.0, 1.0);
    }
    if (what == 0) {
        // Dónde estoy en la calzada: lado, distancia al eje. El callejón no tiene.
        vec3 road = h.albedo;
        bool avenue = road.z < 0.5;
        float side = (avenue ? p.x : p.y) - road.x, run = avenue ? p.y : p.x, half_ = road.y;
        // Cada tramo se asfaltó en su año.
        float age = texRnd(seed, 1u);
        base *= mix(0.72, 1.18, age);
        if (half_ > 3.0) {
            // Rodadas: dos bandas por carril, más oscuras y pulidas; entre ellas, el goteo de aceite.
            float lane = half_ > 7.0 ? 3.3 : 3.35, x = abs(side) - (half_ > 7.0 ? 0.1 : 0.0), in_ = mod(x, lane) - 0.5 * lane;
            if (x < half_ - 2.35) {
                float wheel = exp(-pow((abs(in_) - 0.78) / 0.26, 2.0)), oil = exp(-pow(in_ / 0.22, 2.0)) * smoothstep(0.35, 0.7, valueNoise(vec3(side * 1.5, run * 0.35, 8.0)));
                base *= (1.0 - 0.17 * wheel) * (1.0 - 0.32 * oil);
                s.rough *= 1.0 - 0.14 * wheel;
            } else { // donde se aparca, manchas de motor; junto al bordillo, mugre
                base *= 1.0 - 0.40 * smoothstep(0.66, 0.80, valueNoise(vec3(p * 0.9, 77.0)));
                base *= mix(1.0, 0.55, smoothstep(half_ - 0.55, half_, abs(side)) * mix(0.5, 1.0, stains));
            }
        }
        // Parches: zanjas y bacheos rectangulares, con su borde sellado.
        for (int k = 0; k < 2; ++k) {
            vec2 cell = k == 0 ? vec2(9.0, 13.0) : vec2(4.7, 5.3), g = (avenue ? p : p.yx) / cell + float(k) * 0.37;
            ivec2 gi = ivec2(floor(g));
            uint q = hash2(gi, 11u + uint(k));
            if (texRnd(q, 0u) > (k == 0 ? 0.40 : 0.24)) continue;
            vec2 ext = cell * (k == 0 ? vec2(0.10 + 0.16 * texRnd(q, 1u), 0.16 + 0.28 * texRnd(q, 2u)) : vec2(0.07 + 0.13 * texRnd(q, 1u), 0.08 + 0.14 * texRnd(q, 2u)));
            vec2 at = (fract(g) - 0.5) * cell - (vec2(texRnd(q, 3u), texRnd(q, 4u)) - 0.5) * (cell - 2.0 * ext) * 0.9;
            at += 0.05 * (vec2(valueNoise(vec3(p * 3.0, 1.0)), valueNoise(vec3(p * 3.0, 2.0))) - 0.5);
            float d = max(abs(at.x) - ext.x, abs(at.y) - ext.y), inside = 1.0 - smoothstep(-wide, wide + 0.004, d);
            float fresh = texRnd(q, 5u), step_ = (1.0 - smoothstep(0.0, 0.05 + wide, abs(d))) * clamp(1.0 - wide * 12.0, 0.0, 1.0);
            bump.xz += (abs(at.x) - ext.x > abs(at.y) - ext.y ? vec2(sign(at.x), 0.0) : vec2(0.0, sign(at.y))) * (avenue ? vec2(1) : vec2(1)) * 0.35 * step_ * (fresh > 0.5 ? 1.0 : -1.0);
            base = mix(base, base * mix(0.66, 1.14, fresh) * mix(vec3(1.0), vec3(1.03, 1.0, 0.95), fresh), inside);
            s.rough = mix(s.rough, mix(0.70, 0.95, fresh), inside);
            float seal = (1.0 - smoothstep(0.028, 0.040 + wide, abs(d))) * clamp(1.0 - wide * 9.0, 0.25, 1.0);
            base = mix(base, vec3(0.050, 0.047, 0.043), 0.50 * seal);
            s.rough = mix(s.rough, 0.42, seal);
        }
        // Grietas selladas con alquitrán: serpentean por la calzada.
        float snake = abs(fbm(vec3(p * 0.21, 41.0), 0.0) - 0.5) / 0.21, some = smoothstep(0.50, 0.62, valueNoise(vec3(p / 9.0, 43.0)));
        float tar = (1.0 - smoothstep(0.022, 0.036 + wide, snake)) * some * clamp(1.0 - wide * 7.0, 0.0, 1.0);
        base = mix(base, vec3(0.045, 0.043, 0.04), 0.60 * tar);
        s.rough = mix(s.rough, 0.38, tar);
        bump = normalize(mix(bump, vec3(0, 1, 0), 0.6 * tar));
    }
    if (what == 20) { // la pintura vial se gasta, más donde pisan las ruedas
        base *= mix(0.80, 1.05, fbm(vec3(p * 1.3, 8.0), wide * 1.3));
        float wear = 0.45 * fbm(vec3(p * 9.0, 1.0), wide * 9.0) + 0.25 * fbm(vec3(p * 38.0, 4.0), wide * 38.0) + 0.55 * valueNoise(vec3(p * 0.45, 2.0));
        float gone = smoothstep(0.70, 0.735 + wide * 0.8, wear);
        base = mix(base, vec3(0.20, 0.19, 0.172) * mix(0.75, 1.15, fine), gone);
        s.rough = mix(0.62, 0.9, gone);
    }
    if (ng.y > 0.5) {
        vec3 n = normalize(bump);
        s.n = dot(n, rd) < -0.01 ? n : ng;
    }
    if (what == 2) { // arena: mojada y lisa donde llega el agua, y pisada en lo seco
        float damp = smoothstep(-0.45, -0.75, h.pos.y + 0.10 * valueNoise(vec3(p * 0.3, 4.0)));
        float e = 0.09, q0 = valueNoise(vec3(p * 2.1, 6.0));
        vec2 dune = vec2(valueNoise(vec3((p + vec2(e, 0.0)) * 2.1, 6.0)) - q0, valueNoise(vec3((p + vec2(0.0, e)) * 2.1, 6.0)) - q0) * clamp(0.25 / max(wide * 6.0, 1e-3), 0.0, 1.0);
        s.n = normalize(s.n - vec3(dune.x, 0.0, dune.y) * 1.5);
        if (dot(s.n, rd) > -0.01) s.n = ng;
        base *= mix(1.0, 0.42, damp);
        s.rough = mix(s.rough, 0.18, damp);
        s.n = normalize(mix(s.n, ng, damp));
        return;
    }
    // Lo mojado: el asfalto húmedo es más oscuro y brilla; en los charcos, un espejo.
    float wet = F.roomHi.x;
    if (wet <= 0.0 || ng.y < 0.9 || what == 5 || what == 6 || what == 3) return;
    float level = 0.65 * fbm(vec3(p * 0.16, 21.0), wide * 0.16) + 0.35 * fbm(vec3(p * 0.9, 25.0), wide * 0.9), most = what == 1 || what == 4 ? 0.72 : 1.0;
    level += (0.5 - lift) * 0.10; // el agua se queda en lo hondo
    float edge = mix(0.80, 0.36, wet * most), puddle = smoothstep(edge, edge + 0.045, level), damp = smoothstep(edge - 0.30, edge, level) * min(1.0, wet * 2.5);
    base *= mix(1.0, 0.50, damp);
    s.rough = mix(s.rough, 0.30, 0.8 * damp);
    s.rough = mix(s.rough, 0.02, puddle);
    s.n = normalize(mix(s.n, ng, max(puddle, 0.5 * damp)));
    base *= mix(1.0, 0.7, puddle);
    s.sunlit = mix(s.sunlit, 1.0, puddle);
    s.ao = mix(s.ao, 1.0, puddle);
}

// ---------------------------------------------------------------- paredes

float chipField(vec2 p) { return valueNoise(vec3(p, 51.0)); }
float dFdxApprox(vec2 p, float k) { return (chipField((p + vec2(0.05, 0.0)) * k) - chipField(p * k)) * 20.0; }
float dFdyApprox(vec2 p, float k) { return (chipField((p + vec2(0.0, 0.05)) * k) - chipField(p * k)) * 20.0; }
// param: 0 enfoscado del color del edificio, 1 toldo, 2 enfoscado de su color, 3 ladrillo.
void cityWall(inout Surface s, inout vec3 base, Hit h, Material m, vec3 rd, float cone, vec3 ng) {
    uint seed = objs[h.obj].info.y;
    const int what = int(m.baseU.w) == 11 ? 0 : int(m.baseV.w); // (bajo una pintura, la pared del edificio)
    s.rough = 0.85;
    if (roughLook && what != 1 && what != 5 && what != 6) {
        const vec3 kTile = vec3(0.32, 0.15, 0.09), kClay = vec3(0.30, 0.19, 0.14);
        base = what == 0 ? h.albedo * 0.85 : what == 3 ? kClay : what == 4 ? kTile : m.kdLayer.rgb * 0.85;
        return;
    }
    if (what == 1) { // un toldo: su color, a rayas algunos, y descolorido por el sol
        const vec3 kCloth[8] = vec3[8](vec3(0.60, 0.08, 0.07), vec3(0.06, 0.26, 0.30), vec3(0.10, 0.18, 0.40), vec3(0.72, 0.69, 0.62), vec3(0.68, 0.34, 0.07), vec3(0.09, 0.27, 0.13), vec3(0.08, 0.08, 0.085), vec3(0.55, 0.22, 0.30));
        base = kCloth[min(int(texRnd(seed, 12u) * 8.0), 7)];
        if (texRnd(seed, 17u) < 0.4 && fract(h.uv.x * 2.2) < 0.5) base = vec3(0.74, 0.72, 0.66);
        base = mix(base, vec3(luma(base)) * 1.25, 0.12 + 0.25 * fbm(vec3(h.pos.xz * 0.8, h.pos.y), cone));
        return;
    }
    if (what == 5) { // buganvillas: magenta casi siempre
        const vec3 kFlower[6] = vec3[6](vec3(0.62, 0.05, 0.26), vec3(0.62, 0.05, 0.26), vec3(0.72, 0.10, 0.14), vec3(0.42, 0.06, 0.36), vec3(0.78, 0.30, 0.06), vec3(0.78, 0.74, 0.70));
        base = kFlower[min(int(texRnd(seed, 5u) * 6.0), 5)] * mix(0.75, 1.2, valueNoise(h.objPos * 7.0));
        return;
    }
    if (what == 6) { // lona
        base = m.kdLayer.rgb * h.albedo * mix(0.85, 1.05, fbm(h.pos * 1.7, cone * 1.7));
        return;
    }
    vec3 tint = what == 0 ? h.albedo : m.kdLayer.rgb;
    bool wall = abs(ng.y) < 0.5;
    vec3 T = wall ? normalize(vec3(ng.z, 0.0, -ng.x)) : vec3(1, 0, 0), B = wall ? vec3(0, 1, 0) : vec3(0, 0, -1);
    if (what == 4) { // tejas, a favor de la pendiente
        T = normalize(cross(vec3(0, 1, 0), ng) + vec3(1e-5, 0, 0));
        B = cross(ng, T);
    }
    vec2 p = vec2(dot(h.pos, T), dot(h.pos, B)); // metros a lo largo y a lo alto
    float px = cone / max(abs(dot(rd, ng)), 0.15);
    // De qué está hecha: enfoscado fino, basto, cuarteado o desconchado, ladrillo pintado, bloque, o azulejo en los bajos.
    float kind = what == 0 ? texRnd(seed, 21u) : 0.0;
    p += what == 0 || what == 3 ? vec2(texRnd(seed, 51u), 0.0) * 40.0 : vec2(0.0); // cada edificio, por otro trozo de textura
    float grain = 1.0;
    int look = what == 4 ? 12 : !wall || what == 2 ? 6 : what == 3 ? 10 : texRnd(seed, 24u) < 0.16 && h.objPos.y < 4.0 ? 13 // (zócalo de azulejo)
             : kind < 0.30 ? 6 : kind < 0.40 ? 7 : kind < 0.62 ? 8 : kind < 0.82 ? 11 : 9;
    const float kSize[14] = float[14](1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 2.0, 2.6, 3.0, 1.8, 2.5, 2.0, 2.5, 2.1), kDepth[14] = float[14](0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.009, 0.016, 0.012, 0.018, 0.022, 0.018, 0.070, 0.010);
    Relief r = reliefAt(look, p, kSize[look], look == 6 || look == 7 || look == 8, kDepth[look], rd, T, B, ng, cone);
    if (look == 12) {
        const vec3 kRoof[4] = vec3[4](vec3(0.44, 0.17, 0.09), vec3(0.36, 0.15, 0.10), vec3(0.25, 0.24, 0.235), vec3(0.50, 0.36, 0.25));
        base = kRoof[min(int(texRnd(seed, 28u) * 4.0), 3)] * r.light * mix(0.75, 1.1, fbm(h.pos * 0.8, cone * 0.8));
    } else if (look == 10) {
        const vec3 kBrick[4] = vec3[4](vec3(1.0, 0.80, 0.72), vec3(0.72, 0.62, 0.60), vec3(1.25, 1.10, 0.92), vec3(1.0, 0.95, 0.95));
        base = mix(vec3(luma(r.color)), r.color, 0.85) * kBrick[min(int(texRnd(seed, 23u) * 4.0), 3)];
    } else if (look == 13) {
        base = r.color * mix(vec3(1.6), h.albedo * 2.4, 0.6);
        r.rough *= 0.5;
        kind = -1.0;
    } else if (look == 7) { // desconchado: donde saltó la pintura no hay color
        base = mix(tint * clamp(r.light, 0.0, 1.25), r.color * 0.9, 1.0 - smoothstep(0.42, 0.66, r.light));
    } else {
        base = tint * mix(1.0, r.light, look == 9 ? 0.9 : look == 6 && what == 0 ? 0.8 : look == 11 ? 0.65 : 0.58);
    }
    grain = clamp(r.light, 0.5, 1.5);
    s.rough = clamp(r.rough, 0.35, 1.0);
    s.ao = r.ao;
    s.sunlit = r.sun;
    vec2 tilt = r.tilt * 1.5;
    // Los bajos de muchos edificios van de otro color.
    if (what == 0 && wall && texRnd(seed, 25u) < 0.45 && h.objPos.y < 3.9) base *= mix(vec3(0.42, 0.44, 0.48), vec3(0.75, 0.62, 0.52), texRnd(seed, 26u));
    if (wall && what != 2) {
        // El tiempo: chorretones que bajan del peto y de los alféizares, salpicaduras abajo, y desconchones con el cemento a la vista.
        float drip = fbm(vec3(p.x * 1.7, p.y * 0.11, float(seed & 31u)), px * 1.7), run = fbm(vec3(p.x * 7.0, p.y * 0.30, 3.0), px * 7.0);
        base *= 1.0 - 0.42 * smoothstep(0.52, 0.80, drip) * mix(0.55, 1.0, run);
        base *= mix(1.0, 0.70, smoothstep(0.9, 0.0, h.objPos.y + 0.5 * valueNoise(vec3(p.x * 1.1, 4.0, 1.0)) - 0.2));
        base *= mix(0.90, 1.07, valueNoise(vec3(p / 6.5, 17.0)));
        float worn = texRnd(seed, 27u);
        if (what == 0 && worn > 0.45 && kind >= 0.0) {
            float chip = fbm(vec3(p * 0.62, 51.0), px * 0.62) + 0.22 * (fbm(vec3(p * 5.0, 52.0), px * 5.0) - 0.5) + 0.10 * smoothstep(2.0, 0.0, h.objPos.y), at = mix(0.80, 0.70, worn);
            float bare = smoothstep(at, at + 0.012 + px * 0.6, chip);
            base = mix(base, vec3(0.33, 0.31, 0.28) * grain * mix(0.8, 1.1, fbm(vec3(p * 12.0, 6.0), px * 12.0)), bare);
            s.rough = mix(s.rough, 0.95, bare);
            // El canto de lo que queda de enfoscado hace escalón.
            float rim = bare * (1.0 - bare) * 4.0;
            s.ao *= 1.0 - 0.5 * rim;
            tilt += vec2(dFdxApprox(p, 0.62), dFdyApprox(p, 0.62)) * 0.8 * rim;
        }
        // Repintado: el rodillo tapó algo con un color que no casaba.
        vec2 g = p / vec2(3.7, 2.9);
        uint q = hash2(ivec2(floor(g)), seed);
        if (what == 0 && h.objPos.y < 3.0 && texRnd(q, 1u) < 0.22) {
            vec2 e = abs(fract(g) - 0.5) - vec2(0.16 + 0.2 * texRnd(q, 2u), 0.12 + 0.16 * texRnd(q, 3u)) + 0.05 * (fbm(vec3(p * 3.0, 9.0), px * 3.0) - 0.5);
            base = mix(base, luma(base) * mix(vec3(0.95, 0.92, 0.86), vec3(0.72, 0.74, 0.76), texRnd(q, 4u)) * 1.1, 0.8 * (1.0 - smoothstep(-0.005, 0.01, max(e.x, e.y))));
        }
    }
    base = min(base, vec3(0.86));
    vec3 n = normalize(ng + T * tilt.x + B * tilt.y);
    s.n = dot(n, rd) < -0.02 ? n : ng;
}

// ---------------------------------------------------------------- murales, grafitis, carteles y señales

float segment(vec2 p, vec2 a, vec2 b) { vec2 q = p - a, d = b - a; return length(q - d * clamp(dot(q, d) / dot(d, d), 0.0, 1.0)); }
vec3 vivid(float h) { return clamp(0.52 + 0.50 * cos(6.2831853 * (h + vec3(0.0, 0.33, 0.67))), 0.03, 0.92); }

vec3 muralColor(vec2 uv, uint seed) { // uv.y de 0 a 1; uv.x, en las mismas unidades
    float a = texRnd(seed, 41u), b = texRnd(seed, 42u), style = texRnd(seed, 43u);
    vec3 c;
    if (style < 0.40) { // puesta de sol con palmeras
        float y = uv.y + 0.02 * sin(uv.x * 9.0);
        c = mix(vivid(a), vivid(a + 0.18 + 0.15 * b), floor(clamp(y, 0.0, 1.0) * 9.0) / 9.0);
        vec2 sun = uv - vec2(1.0 + b, 0.52);
        if (length(sun) < 0.30 && (sun.y > 0.02 || fract(sun.y * 16.0) > 0.35)) c = mix(vec3(0.92, 0.70, 0.20), vec3(0.92, 0.25, 0.30), smoothstep(0.25, -0.25, sun.y));
        if (uv.y < 0.20 + 0.03 * sin(uv.x * 7.0 + 1.0)) c = mix(vec3(0.03, 0.13, 0.25), vec3(0.10, 0.45, 0.55), step(0.5, fract(uv.y * 24.0 + 0.25 * sin(uv.x * 11.0))));
        for (int k = -1; k <= 1; ++k) {
            float cell = floor(uv.x / 0.85) + float(k), r = hash3(ivec3(int(cell), int(seed & 1023u), 5));
            vec2 foot = vec2((cell + 0.25 + 0.5 * r) * 0.85, 0.0), top = foot + vec2(0.16 * (r - 0.5), 0.48 + 0.34 * r), q = uv - top;
            float d = segment(uv, foot, top) - 0.012;
            float an = atan(q.y, q.x), len = length(q);
            float leaf = len < 0.24 ? abs(fract(an / 6.2831853 * 9.0 + 0.9 * len + r) - 0.5) - 0.40 + 1.5 * len : 1.0;
            if (d < 0.0 || leaf < 0.0) c = vec3(0.02, 0.025, 0.06);
        }
    } else if (style < 0.72) { // triángulos de colores
        vec2 q = uv * 4.0;
        q.x += 0.5 * q.y;
        vec2 id = floor(q), f = fract(q);
        float up = step(f.x + f.y, 1.0), r = hash3(ivec3(ivec2(id), int(up) + int(seed & 255u) * 2));
        c = vivid(a + 0.42 * r) * mix(0.55, 1.0, hash3(ivec3(ivec2(id), 9 + int(up))));
        if (r > 0.86) c = vec3(0.88);
    } else { // ondas
        float w = uv.y * 6.5 + 1.3 * sin(uv.x * 2.6 + 6.0 * a) + 0.6 * sin(uv.x * 5.9 + 3.0 * b), k = floor(w);
        c = vivid(a + 0.13 * k) * mix(0.65, 1.0, fract(k * 0.37));
        if (fract(w) < 0.10) c = vec3(0.90, 0.88, 0.82);
    }
    return c * 0.80;
}

// what: 0 mural, 1 grafiti (con la pared detrás: base), 2 carteles, 3 señales.
void cityPaint(inout Surface s, inout vec3 base, Hit h, int what, float cone) {
    uint seed = objs[h.obj].info.y;
    vec2 uv = h.uv;
    if (what > 1) s.rough = 0.65;
    if (what == 0) {
        vec3 paint = muralColor(uv, seed);
        paint = mix(vec3(luma(paint)), paint, 0.68) * 0.85; // descolorida, y sobre el relieve de la pared
        base = mix(paint * clamp(luma(base) / 0.55, 0.55, 1.25), base, 0.30 * smoothstep(0.55, 0.75, fbm(vec3(h.pos * 1.9), cone * 1.9))) * mix(0.72, 1.06, fbm(vec3(h.pos.xz * 1.1, h.pos.y * 0.5), cone)) * mix(0.9, 1.05, fbm(vec3(h.pos * 14.0), cone * 14.0));
    } else if (what == 1) { // una firma: letras gordas y torcidas con su borde
        float tag = floor(uv.x / 10.0 + 1e-4), x = uv.x - 10.0 * tag; // x cuenta letras
        uint q = seed ^ uint(tag) * 7919u;
        vec2 g = vec2(fract(x), (uv.y - 0.12) / 0.76);
        ivec2 id = ivec2(int(floor(x)), 0);
        uint l = hash2(id, q);
        g.x += 0.20 * (g.y - 0.5) * (texRnd(l, 1u) - 0.3) + 0.03 * sin(g.y * 7.0 + 6.0 * texRnd(l, 2u));
        float d = 1.0;
        vec2 a = vec2(0.20, 0.10), b;
        for (int k = 0; k < 4; ++k) { // cada letra, cuatro trazos
            b = vec2(0.18 + 0.62 * texRnd(l, uint(10 + 2 * k)), k % 2 == 0 ? 0.88 : 0.12 + 0.3 * texRnd(l, uint(11 + 2 * k)));
            d = min(d, segment(g, a, b));
            a = b;
        }
        d += 0.02 * (fbm(vec3(h.pos * 9.0), cone * 9.0) - 0.5);
        vec3 ink = vivid(texRnd(q, 5u) + 0.12 * g.y);
        ink = mix(vec3(luma(ink)), ink, 0.70) * 0.85;
        if (texRnd(q, 6u) < 0.35) ink = vec3(0.62, 0.64, 0.66);
        float fill = 1.0 - smoothstep(0.095, 0.105, d), rim = 1.0 - smoothstep(0.135, 0.150, d), mist = exp(-max(d - 0.13, 0.0) * 22.0) * 0.25;
        base = mix(base, ink, mist);
        base = mix(base, vec3(0.015), rim);
        base = mix(base, ink * mix(0.75, 1.1, g.y), fill);
        if (fill > 0.5 && d < 0.10 && d > 0.06 && g.y > 0.5) base = mix(base, vec3(0.85), 0.5);
        s.rough = mix(s.rough, 0.45, rim);
    } else if (what == 2) { // carteles: bloques de color, una figura y líneas de texto
        uint q = texMix(seed ^ uint(int(floor(h.objPos.x * 1.55 + 200.0)) * 31 + int(floor(h.objPos.z * 1.55 + 200.0)) * 131));
        float a = texRnd(q, 1u);
        base = mix(vivid(a), vec3(0.80, 0.77, 0.70), step(0.55, texRnd(q, 2u)));
        vec2 c = uv - vec2(0.5, 0.58);
        float shape = texRnd(q, 3u) < 0.5 ? length(c * vec2(0.7, 1.0)) - 0.24 : max(abs(c.x) - 0.32, abs(c.y) - 0.2 - 0.1 * sin(uv.x * 8.0));
        if (shape < 0.0) base = vivid(a + 0.45) * (0.5 + 0.7 * fbm(vec3(uv * 7.0, a * 90.0), 0.0));
        if (uv.y < 0.26 && uv.y > 0.06 && abs(uv.x - 0.5) < 0.40 && fract(uv.y * 17.0) < 0.55 && hash3(ivec3(int(uv.x * 34.0), int(uv.y * 17.0), int(q & 511u))) > 0.22) base = vec3(0.04);
        if (uv.y > 0.86 && uv.y < 0.95 && abs(uv.x - 0.5) < 0.36 && hash3(ivec3(int(uv.x * 14.0), 3, int(q & 511u))) > 0.18) base = vec3(0.05, 0.05, 0.06);
        base *= mix(0.65, 1.0, fbm(vec3(h.pos * 2.3), cone)) * 0.85;
        // Rasgado: asoma lo de debajo.
        if (fbm(vec3(uv * 3.0, float(q & 255u)), 0.0) > 0.70) base = vec3(0.55, 0.52, 0.46);
    } else { // aparcamiento, stop, límite de velocidad, sentido único y su placa
        int k = int(uv.x);
        vec2 p = vec2(fract(uv.x), uv.y);
        s.rough = 0.35;
        vec2 e = min(p, 1.0 - p);
        base = vec3(0.78);
        if (k == 0) {
            base = p.y > 0.60 && length((p - vec2(0.5, 0.79)) * vec2(1.0, 1.0)) < 0.15 ? vec3(0.45, 0.02, 0.02) : base;
            if (p.y < 0.52 && p.y > 0.08 && fract(p.y * 9.0) < 0.5 && e.x > 0.12 && hash3(ivec3(int(p.x * 16.0), int(p.y * 9.0), 1)) > 0.2) base = vec3(0.45, 0.02, 0.02);
        } else if (k == 1) {
            vec2 q = abs(p - 0.5) * 2.0;
            bool oct = max(max(q.x, q.y), (q.x + q.y) * 0.7071) < 0.93;
            base = oct ? vec3(0.50, 0.015, 0.02) : vec3(0.35);
            if (oct && q.y < 0.30 && q.x < 0.70 && fract((p.x - 0.15) * 5.7) > 0.25) base = abs(fract((p.y - 0.35) * 5.0) - 0.5) < 0.16 ? vec3(0.50, 0.015, 0.02) : vec3(0.80);
        } else if (k == 2) {
            if (p.y < 0.56 && p.y > 0.12 && e.x > 0.16 && fract(p.x * 2.0) > 0.14 && !(abs(fract(p.x * 2.0) - 0.55) < 0.16 && abs(p.y - 0.34) < 0.13)) base = vec3(0.03);
            if (p.y > 0.66 && p.y < 0.90 && fract(p.y * 7.0) < 0.55 && e.x > 0.14 && hash3(ivec3(int(p.x * 14.0), int(p.y * 7.0), 2)) > 0.15) base = vec3(0.03);
        } else if (k == 3) {
            base = vec3(0.03);
            float arrow = abs(p.y - 0.5) - (p.x > 0.62 ? (0.94 - p.x) * 0.9 : 0.10);
            if (arrow < 0.0 && p.x > 0.08 && p.x < 0.94) base = vec3(0.78);
        } else {
            base = vec3(0.02, 0.16, 0.07);
            if (abs(p.y - 0.5) < 0.22 && e.x > 0.12 && hash3(ivec3(int(p.x * 12.0), 7, 3)) > 0.2) base = vec3(0.78);
        }
        if (min(e.x, e.y) < 0.03) base = mix(base, vec3(0.05), 0.7);
        base *= mix(0.75, 1.0, fbm(vec3(h.pos * 3.0), cone));
    }
}

// ---------------------------------------------------------------- lo que hace cada clase de material (Material::kind)

// f0: el reflejo de frente, si no es el normal.
void citySurface(inout Surface s, inout vec3 base, inout float metal, inout vec3 f0, Hit h, Material m, vec3 rd, float cone, vec3 ng) {
    const int kind = int(m.baseU.w);
    uint seed = objs[h.obj].info.y;
    if (kind == 0) {
        if (s.leaf) {
            base = mix(vec3(luma(base)), base, 0.78) * mix(vec3(0.92, 0.84, 0.60), vec3(1.30, 1.10, 0.82), texRnd(seed, 3u));
        } // cada planta, un verde
    } else if (kind == 1 || kind == 11) {
        if (kind == 1 || m.baseV.w < 1.5) cityWall(s, base, h, m, rd, cone, ng);
        if (kind == 11) cityPaint(s, base, h, int(m.baseV.w), cone); // encima de la pared
        metal = 0.0;
    } else if (kind == 2 || kind == 6) {
        bool shop = kind == 2 && m.baseV.w > 0.5, tower = kind == 6;
        vec3 T = normalize(h.tangent.xyz - ng * dot(ng, h.tangent.xyz) + vec3(1e-6));
        vec3 d = vec3(dot(rd, T), rd.y, max(-dot(rd, ng), 0.02));
        vec2 uv = tower ? h.uv * vec2(1.0 / 3.0, 1.0) : h.uv;
        vec3 size = tower ? vec3(4.5, 3.6, 7.0) : shop ? vec3(4.0, 4.2, 5.0) : vec3(3.1, 3.2, 4.2);
        vec2 cell = floor(uv), at = uv - cell;
        uint room = seed ^ texMix(uint(int(cell.x) + 900) * 131u + uint(int(cell.y) + 900) * 7919u + uint(int(ng.x * 3.0 + 9.0)) * 37u + uint(int(ng.z * 3.0 + 9.0)) * 101u);
        s.rough = 0.02;
        base = vec3(0.0);
        { // un vidrio de verdad no es plano: cada hoja está algo torcida y hace aguas
            uint pane = texMix(room + uint(int(floor(at.x * 2.0))));
            vec2 w = (vec2(texRnd(pane, 61u), texRnd(pane, 62u)) - 0.5) * 0.022;
            vec2 q = at * size.xy;
            w += (vec2(valueNoise(vec3(q * 1.1, float(pane & 63u))), valueNoise(vec3(q * 1.1, float(pane & 63u) + 80.0))) - 0.5) * 0.020;
            s.n = normalize(ng + T * w.x + vec3(0, 1, 0) * w.y);
            if (dot(s.n, rd) > -0.01) s.n = ng;
        }
        if (tower) {
            f0 = mix(vec3(0.09, 0.12, 0.14), vec3(0.16, 0.15, 0.12), texRnd(seed, 5u));
            float px = cone / size.y;
            vec2 b = vec2(abs(fract(h.uv.x + 0.5) - 0.5) * 1.5, min(at.y, 1.0 - at.y) * size.y);
            if (min(b.x, b.y) < 0.035) { // montantes
                base = vec3(0.30, 0.31, 0.32);
                metal = 1.0;
                s.rough = 0.35;
                f0 = vec3(-1.0);
                return;
            }
            if (at.y < 0.24) { // el canto del forjado, tras un vidrio opaco
                base = vec3(0.035, 0.045, 0.05);
                return;
            }
        }
        bool lit = cityNight() ? texRnd(room, 0u) < (shop ? 0.8 : tower ? 0.42 : 0.40) : shop && texRnd(room, 0u) < 0.6;
        // Cortinas y estores: por detrás del cristal, con la luz de fuera o la de dentro.
        float cover = texRnd(room, 13u), style = texRnd(room, 14u);
        bool cloth = !shop && (tower ? style < 0.45 && at.y > 1.0 - 0.6 * cover : style < 0.35 ? abs(at.x - 0.5) > 0.42 - 0.30 * cover : style < 0.65 && at.y > 0.86 - 0.55 * cover);
        if (cloth) {
            vec3 c = mix(vec3(0.62, 0.58, 0.50), vec3(0.55, 0.60, 0.62), texRnd(room, 15u));
            c *= style < 0.35 ? 0.82 + 0.18 * sin(at.x * 130.0) : 0.90 + 0.10 * sin(at.y * 160.0);
            base = c * 0.55;
            if (lit) s.emission = c * vec3(1.0, 0.66, 0.38) * 1.7;
        } else {
            s.emission = roughLook ? (lit ? vec3(0.9, 0.62, 0.38) : cityAmbient() * 0.03) : roomBehind(vec3(at * size.xy, 0.0), d, size, room, shop, lit) * 0.9;
        }
    } else if (kind == 3) {
        cityGround(s, base, h, m, rd, cone, ng);
        metal = 0.0;
    } else if (kind == 12) { // casas de verdad: la misma, pintada de otro color
        if (m.baseV.w > 0.5) { // cubierta lisa
            const vec3 kSheet[6] = vec3[6](vec3(0.30, 0.31, 0.31), vec3(0.42, 0.40, 0.36), vec3(0.22, 0.10, 0.07), vec3(0.09, 0.14, 0.12), vec3(0.14, 0.17, 0.21), vec3(0.50, 0.49, 0.46));
            base = kSheet[min(int(texRnd(seed, 71u) * 6.0), 5)];
        } else {
            vec3 paint = h.albedo / max(maxc(h.albedo), 0.1);
            base *= mix(vec3(1.0), paint * 1.08, 0.75 * step(0.35, texRnd(seed, 72u)));
        }
        base *= mix(0.78, 1.06, fbm(vec3(h.pos.xz * 0.7, h.pos.y * 0.35), cone * 0.7));
        if (abs(ng.y) < 0.5) base *= mix(1.0, 0.72, smoothstep(0.7, 0.0, h.objPos.y));
    } else if (kind == 9) { // tronco de palmera: anillos, fibras y manchas
        float y = h.objPos.y * 7.5 + 0.5 * valueNoise(h.objPos * 3.0), a = atan(h.objPos.x, h.objPos.z), sharp = clamp(0.05 / max(cone, 1e-4), 0.0, 1.0);
        float ring = abs(fract(y) - 0.5) * 2.0;
        base *= mix(1.0, mix(0.70, 1.05, smoothstep(0.0, 0.35, ring)), sharp) * mix(0.62, 1.30, fbm(vec3(a * 2.0, h.objPos.y * 1.7, float(seed & 63u)), cone * 2.0));
        base *= mix(1.0, 0.72 + 0.5 * valueNoise(vec3(h.objPos.x * 60.0, h.objPos.y * 5.0, h.objPos.z * 60.0)), sharp);
    } else if (kind == 10) { // briznas: de la raíz oscura a la punta
        base *= mix(0.55, 1.60, h.uv.y) * mix(vec3(0.80, 0.92, 0.75), vec3(1.75, 1.42, 1.75), smoothstep(0.35, 0.75, 0.6 * valueNoise(vec3(h.pos.xz / 5.1, 12.0)) + 0.4 * valueNoise(vec3(h.pos.xz * 1.6, 13.0))));
    } else if (kind == 5) {
        s.emitter = cityNight();
        s.emission *= s.emitter ? 2.2 : 0.0;
    } else if (kind == 7) {
        s.emission = h.albedo;
        s.emitter = true;
    } else if (kind == 8) { // la chapa: del color de cada coche, con algo de polvo en los bajos
        // param: 0 lisa, 1 con textura (su alfa dice qué es chapa), 2 con su propia pintura (taxi, policía).
        float paint = 1.0;
        if (m.baseV.w > 1.5) paint = 0.0;
        else if (m.baseV.w > 0.5) {
            paint = textureLod(textures[nonuniformEXT(int(m.kdLayer.w))], vec2(dot(m.baseU.xyz, vec3(h.uv, 1.0)), dot(m.baseV.xy, h.uv) + m.baseV.z), 1.0).a;
            base = mix(base, base * h.albedo, paint);
        } else base = h.albedo;
        // Dos de cada tres son metalizados: el pigmento devuelve la luz sobre todo hacia el reflejo, y de lado se ve oscuro.
        if (texRnd(seed, 33u) < 0.66) {
            float grain = clamp(1.0 - cone * 900.0, 0.0, 1.0) * (hash3(ivec3(floor(h.objPos * 1600.0))) - 0.5);
            s.flake = base * paint * (0.85 + 0.5 * grain);
            base *= 1.0 - 0.55 * paint;
        }
        float dust = 0.5 * texRnd(seed, 31u) * smoothstep(0.55, 0.10, h.objPos.y) * mix(0.3, 1.0, fbm(vec3(h.objPos * 4.0), cone * 4.0)); // sólo en los bajos
        base = mix(base, vec3(0.20, 0.18, 0.15), dust);
        s.flake *= 1.0 - dust;
        s.rough = 0.03; // el barniz, siempre un espejo
        metal = 0.0;
        f0 = vec3(0.055 * (1.0 - dust));
    }
}

// ---------------------------------------------------------------- el mar de la playa

bool isSea(Hit h) { return h.kind == 1 && triangles[h.tri].material >= 0 && int(materials[triangles[h.tri].material].baseU.w) == 4; }

// Color y brillo del agua, sin su reflejo. h sale con la normal de las olas y cuánto refleja. h.albedo = (dónde empieza
// la orilla, dónde acaba, -): de ahí sale la profundidad (Maker::seafront).
vec3 cityWater(inout Hit h, vec3 rd, float cone) {
    float x = h.pos.x - h.albedo.x, shore = h.albedo.y - h.albedo.x, time = F.sunTime.w;
    float depth = max(x < shore ? 2.2 * x / shore - 1.15 : 1.05 + 0.055 * (x - shore), 0.0);
    depth *= mix(0.75, 1.3, valueNoise(vec3(h.pos.xz / 47.0, 3.0)));
    shadeWater(h, rd, cone);
    vec3 L = F.sunColor.rgb * max(F.sunTime.y, 0.0) + cityAmbient() * 1.4;
    // El agua se come primero el rojo: sobre arena clara, turquesa; mar adentro, azul.
    vec3 body = vec3(0.0025, 0.014, 0.030) + vec3(0.30, 0.27, 0.20) * exp(-depth * 2.0 * vec3(0.62, 0.115, 0.085));
    // La espuma de las olas que llegan a la orilla.
    float n = fbm(vec3(h.pos.xz * 0.35, 0.15 * time), cone), front = sin(depth * 5.0 + 0.8 * time + 5.0 * valueNoise(vec3(h.pos.z / 21.0, 0.05 * time, 1.0)));
    float lace = fbm(vec3(h.pos.xz * 2.2, 0.3 * time), cone * 2.2);
    float foam = smoothstep(0.75, 1.0, front) * smoothstep(1.1, 0.3, depth) * smoothstep(0.38, 0.62, 0.5 * n + 0.5 * lace) + smoothstep(0.10, 0.0, depth) * smoothstep(0.35, 0.6, lace);
    h.refl *= 1.0 - 0.8 * min(foam, 1.0);
    return L * mix(body, vec3(0.75), clamp(foam, 0.0, 1.0) * 0.8) * (1.0 - h.refl) * mix(1.0, 0.6, F.sunColor.w);
}
