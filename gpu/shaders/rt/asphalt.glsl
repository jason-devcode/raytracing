// Asfalto calculado donde da el rayo: ninguna textura, sólo una semilla.
//
// No es "ruido con color": se construye como el de verdad y cada cosa tiene su causa.
//   - Áridos: piedra machacada de tres tamaños, cada una con su forma, su altura y su color (celdas de Voronoi con pesos).
//   - Betún: rellena lo que queda entre ellas y las cubre de una película, que el tráfico gasta: lo alto queda desnudo y pulido.
//   - Donde el betún ha envejecido, las piedras saltan y dejan su hueco.
//   - Grietas: los bordes de unas celdas muy grandes y retorcidas; en lo más dañado, otra red pequeña (la "piel de cocodrilo").
//   - Polvo, que se queda en lo hondo; goteos de aceite; y gravilla suelta encima.
//
// Todo en metros. w: lo que mide el píxel sobre la superficie. Cada detalle se apaga al acercarse a ese tamaño y deja su media, que es
// lo que hacen los mipmaps con una textura; si no, de lejos sería un hervidero de puntos.

const float kCoarse = 0.0100, kFine = 0.0052, kSand = 0.0022; // tamaño de los áridos
const float kDepth = 0.0075;                  // de lo más alto a lo más hondo

uint cellHash(ivec2 c, uint salt) { return texMix(uint(c.x) * 73856093u ^ uint(c.y) * 19349663u ^ (salt + uint(F.roomLo.y) * 7919u) * 83492791u); }
float bits(uint h, int from) { return float((h >> from) & 255u) * (1.0 / 255.0); }

// Ruido de gradiente en el plano, de -1 a 1 más o menos.
float noise2(vec2 p, uint salt) {
    ivec2 i = ivec2(floor(p));
    vec2 f = p - vec2(i), u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float v[4];
    for (int k = 0; k < 4; ++k) {
        ivec2 o = ivec2(k & 1, k >> 1);
        uint h = cellHash(i + o, salt);
        vec2 g = vec2(float(h & 0xFFFFu), float(h >> 16)) * (2.0 / 65535.0) - 1.0;
        v[k] = dot(g, f - vec2(o));
    }
    return 1.5 * mix(mix(v[0], v[1], u.x), mix(v[2], v[3], u.x), u.y);
}
// Varias octavas, desde un tamaño (en metros) hacia abajo; las que no caben en el píxel no se calculan.
float fractal(vec2 p, float size, int octaves, float w, uint salt) {
    float sum = 0.0, a = 0.5;
    for (int i = 0; i < octaves; ++i) {
        float keep = 1.0 - smoothstep(0.25, 0.7, w / size);
        if (keep <= 0.0) break;
        sum += a * keep * noise2(p / size, salt + uint(i));
        p = mat2(0.8, -0.6, 0.6, 0.8) * p;
        size *= 0.47;
        a *= 0.5;
    }
    return sum;
}

// Una capa de piedras. gap: distancia al borde de la suya, en celdas (0 en el borde).
struct Stone { uint id; float gap; vec2 from; };
Stone stoneAt(vec2 q, uint salt) {
    ivec2 b = ivec2(floor(q));
    vec2 f = q - vec2(b);
    float d1 = 9.0, d2 = 9.0;
    Stone s;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            uint h = cellHash(b + ivec2(x, y), salt);
            vec2 r = vec2(x, y) + 0.12 + 0.76 * vec2(bits(h, 0), bits(h, 8)) - f;
            // Con metros mezclados la piedra sale redonda o cuadrada; el peso las hace de distinto tamaño.
            float d = length(r) - 0.22 * bits(h, 16);
            if (d < d1) { d2 = d1; d1 = d; s.id = h; s.from = -r; }
            else d2 = min(d2, d);
        }
    s.gap = d2 - d1;
    return s;
}

// ---------------------------------------------------------------- de cerca, sin fondo
//
// Lo que se va descubriendo al acercarse. No hay un nivel último: se añaden capas, cada una a menos de la mitad de la anterior, hasta
// llegar al tamaño del píxel. De lejos no se calcula ninguna; a un dedo del suelo, siete u ocho. Cada una entra poco a poco, así que
// no se ve aparecer.
//
// Se calcula en 3D, no en el plano: así una pared tiene el mismo grano que el suelo. Mirado sólo desde arriba, en los costados de las
// piedras se estiraba en rayas verticales.

// Cuánto se ve ya algo de este tamaño.
float shown(float size, float w) { return 1.0 - smoothstep(0.22, 0.60, w / size); }

uint cellHash3(ivec3 c, uint salt) { return texMix(uint(c.x) * 73856093u ^ uint(c.y) * 19349663u ^ uint(c.z) * 39916801u ^ (salt + uint(F.roomLo.y) * 7919u) * 83492791u); }
float noise3(vec3 p, uint salt) {
    ivec3 i = ivec3(floor(p));
    vec3 f = p - vec3(i), u = f * f * (3.0 - 2.0 * f);
    float v[8];
    for (int k = 0; k < 8; ++k) {
        ivec3 o = ivec3(k & 1, (k >> 1) & 1, k >> 2);
        uint h = cellHash3(i + o, salt);
        v[k] = dot(vec3(bits(h, 0), bits(h, 8), bits(h, 16)) * 2.0 - 1.0, f - vec3(o));
    }
    return 1.4 * mix(mix(mix(v[0], v[1], u.x), mix(v[2], v[3], u.x), u.y), mix(mix(v[4], v[5], u.x), mix(v[6], v[7], u.x), u.y), u.z);
}
// La rugosidad, de todas las escalas desde `from` hasta el píxel, en metros. stone: 1 piedra (aristas y escalones), 0 betún (redondo).
float roughness(vec3 P, float w, float from, float stone) {
    float sum = 0.0, size = from, patchy = clamp(0.95 + 1.2 * noise2(P.xz * 130.0, 197u) + 0.7 * noise2(P.xz * 37.0, 198u), 0.35, 1.8);
    for (int i = 0; i < 9; ++i) {
        float s = shown(size, w);
        if (s <= 0.0) break;
        float n = noise3(P / size, 150u + uint(i));
        // En la piedra, aristas. En el betún, granos sueltos: sólo asoman las crestas, y más en unos corros que en otros.
        n = mix((max(n, 0.0) * 1.5 - 0.25 * abs(n)) * patchy, mix(n, abs(n) * 2.0 - 0.5, 0.40), stone);
        sum += s * size * mix(0.230, 0.110, stone) * n;
        P = P.yzx + size * 0.7;
        size *= 0.46;
    }
    return sum;
}
struct Close {
    vec3 n;      // la normal, ya con ello
    float height;
    vec3 tint;   // por cuánto se multiplica el color
    float gloss; // cuánto más pulido
};
// steep: en las paredes la rugosidad se calcula aquí; en lo demás ya viene en el relieve guardado (ground_cache.glsl).
Close closeUp(vec3 P, vec3 n, float w, float from, float stone, uint id, float strength, float steep) {
    Close c;
    float e = max(w * 0.6, 3e-6);
    c.height = roughness(P, w, from, stone);
    vec3 slope = vec3(0);
    if (steep > 0.05) slope = steep * (vec3(roughness(P + vec3(e, 0, 0), w, from, stone), roughness(P + vec3(0, e, 0), w, from, stone), roughness(P + vec3(0, 0, e), w, from, stone)) - c.height) / e;
    c.tint = vec3(1.0 + clamp(c.height / from * 1.6, -0.25, 0.25));
    c.gloss = 0.0;
    if (stone > 0.01) {
        // Los cristales del mineral, y entre ellos otros menores. Van soldados: no hay surcos, se distinguen por su tono, por la cara que
        // enseñan al partirse la piedra y porque alguno brilla.
        float grain = 0.00075 * (0.7 + 0.8 * bits(id, 6));
        for (int k = 0; k < 3; ++k) {
            float s = shown(grain, w) * stone;
            if (s <= 0.0) break;
            // Un corte cualquiera de cristales en 3D: el plano del corte gira con la pared.
            vec3 q3 = P / grain + 0.45 * vec3(noise3(P / grain * 1.3, 190u), noise3(P / grain * 1.3 + 8.0, 191u), noise3(P / grain * 1.3 + 16.0, 192u));
            Stone m = stoneAt(vec2(q3.x + 0.71 * q3.y, q3.z - 0.62 * q3.y) * vec2(1.0, 0.72 + 0.5 * bits(id, 14)), 170u + uint(k));
            float v = bits(m.id, 8), kind = bits(m.id, 24);
            vec3 tone = kind < 0.20 ? vec3(0.40, 0.38, 0.37)                       // mica o piroxeno: oscuro
                      : kind < 0.62 ? vec3(1.02, 1.0, 0.98) * (0.74 + 0.48 * v)    // feldespato
                      : vec3(1.24, 1.22, 1.17) * (0.88 + 0.38 * v);                // cuarzo
            c.tint *= mix(vec3(1.0), tone, s * (k == 0 ? 0.72 : 0.42));
            slope += s * 0.30 * (vec3(bits(m.id, 0), bits(m.id, 4), bits(m.id, 12)) - 0.5);
            c.gloss += s * (kind < 0.10 ? 0.45 : kind > 0.80 ? 0.25 : 0.0) * (k == 0 ? 1.0 : 0.5);
            grain *= 0.23;
        }
    }
    if (stone < 0.99) { // el betún: arena fina pegada, cada grano de su color
        float grain = 0.00080;
        for (int k = 0; k < 3; ++k) {
            float s = shown(grain, w) * (1.0 - stone);
            if (s <= 0.0) break;
            Stone m = stoneAt(vec2(P.x + 0.71 * P.y, P.z - 0.62 * P.y) / grain + 3.3, 180u + uint(k));
            float size = 0.35 + 0.65 * bits(m.id, 16), r = length(m.from) / (0.52 * size);
            if (bits(m.id, 24) < 0.38 && r < 1.0) {
                float edge = smoothstep(1.0, 0.75, r);
                c.tint *= mix(vec3(1.0), vec3(1.75, 1.66, 1.48) * (0.45 + 0.9 * bits(m.id, 8)), s * edge * 0.8);
                slope += s * edge * vec3(-m.from.x, 0.0, -m.from.y) * 1.1 / size; // redondo
            }
            grain *= 0.27;
        }
    }
    slope *= strength;
    c.n = normalize(n - (slope - n * dot(slope, n)));
    return c;
}

// Lo que cambia despacio: se calcula una vez por rayo.
struct Ground {
    float wear;        // 0 recién hecho, 1 muy gastado
    float loose;       // cuántas piedras han saltado
    float dust, oil;
    float tone;
};

Ground groundAt(vec2 p, float w) {
    Ground g;
    float broad = fractal(p, 5.0, 4, w, 10u), mid = fractal(p + 31.0, 0.7, 4, w, 20u);
    g.wear = clamp(F.roomLo.z + 0.55 * broad + 0.35 * mid, 0.0, 1.0);
    float bad = smoothstep(0.10, 0.45, fractal(p + 90.0, 3.2, 4, w, 30u) + 0.35 * (F.roomLo.w - 0.4));
    g.loose = clamp(0.10 * g.wear + 0.45 * bad * F.roomLo.w, 0.0, 0.7);
    g.dust = clamp(F.roomHi.x * (0.75 + 0.9 * fractal(p + 57.0, 1.1, 6, w, 70u)) + 0.25 * bad * F.roomHi.x, 0.0, 1.0);
    g.tone = 1.0 + 0.16 * broad + 0.24 * mid + 0.16 * fractal(p + 5.0, 0.16, 3, w, 25u);
    // Goteos de aceite: uno por celda, si toca.
    g.oil = 0.0;
    vec2 q = p / 1.7;
    ivec2 c = ivec2(floor(q));
    uint h = cellHash(c, 80u);
    if (bits(h, 0) < 0.45 * F.roomHi.x) {
        vec2 r = (q - vec2(c) - 0.3 - 0.4 * vec2(bits(h, 8), bits(h, 16))) * 1.7;
        float size = 0.03 + 0.13 * bits(h, 24) * bits(h, 24);
        g.oil = (1.0 - smoothstep(0.35, 1.0, length(r) / size + 0.8 * fractal(p, 0.06, 3, w, 81u))) * 0.8;
    }
    return g;
}

// La altura, de 0 a 1 (0,5: la media), y de qué está hecho ese punto. Las grietas las excava ground_volume.glsl.
struct Grain {
    float height;
    float stone;  // 1: la piedra; 0: el betún
    uint id;
    bool pebble;
    vec2 center;  // el de su piedra, en metros
};
// El perfil de una piedra: redondeado hacia el borde y casi plano arriba. Dónde asoma lo decide el betún, que le llega más o menos arriba,
// así que ninguna enseña el contorno recto de su celda.
float boulder(float gap) { float g = 1.0 - clamp(gap * 1.2, 0.0, 1.0); return 1.0 - g * g; }

// full: con el detalle más fino. Al bajar por el relieve y al buscar sombras no hace falta, y es lo que más se repite.
Grain grainAt(vec2 p, Ground g, float w, bool full) {
    Grain r;
    float showCoarse = 1.0 - smoothstep(0.35, 1.1, w / kCoarse), showFine = 1.0 - smoothstep(0.35, 1.1, w / kFine), showSand = full ? 1.0 - smoothstep(0.35, 1.0, w / kSand) : 0.0;
    // Los contornos, torcidos a la escala de media piedra y mellados a la del grano.
    vec2 q = p + vec2(noise2(p * 210.0, 90u), noise2(p * 210.0 + 9.0, 91u)) * 0.0011;
    if (w < 0.0007) q += vec2(noise2(p * 760.0, 98u), noise2(p * 760.0 + 5.0, 99u)) * 0.00032;
    float bed = 0.545 + (0.085 * noise2(p * 95.0, 92u) + 0.05 * noise2(p * 34.0, 89u)) * showCoarse;
    r.height = bed;
    r.stone = 0.0;
    r.id = 0u;
    r.pebble = false;
    r.center = p;
    if (showSand > 0.0) {
        Stone f = stoneAt(q / kSand, 105u);
        float h = mix(bed, 0.375 + (0.10 + 0.13 * bits(f.id, 8)) * boulder(f.gap) + 0.10 * bits(f.id, 24), showSand);
        if (h > r.height) { r.stone = smoothstep(0.0, 0.05, h - r.height) * showSand; r.height = h; r.id = f.id; r.center = p - f.from * kSand; }
    }
    if (showFine > 0.0) {
        Stone f = stoneAt(q / kFine, 100u);
        vec2 tilt = vec2(bits(f.id, 4), bits(f.id, 12)) - 0.5;
        float h = mix(bed, 0.275 + (0.20 + 0.24 * bits(f.id, 8)) * boulder(f.gap) + 0.10 * bits(f.id, 24) + 0.18 * dot(tilt, f.from), showFine);
        if (h > r.height) { r.stone = smoothstep(0.0, 0.05, h - r.height) * showFine; r.height = h; r.id = f.id; r.center = p - f.from * kFine; }
    }
    if (showCoarse > 0.0) {
        Stone c = stoneAt(q / kCoarse, 110u);
        vec2 tilt = vec2(bits(c.id, 4), bits(c.id, 12)) - 0.5;
        if (bits(texMix(c.id), 3) < g.loose * 0.6) { // saltó, y queda su hueco
            float hole = 0.20 * boulder(c.gap) * showCoarse;
            r.height -= hole;
            r.stone *= 1.0 - smoothstep(0.02, 0.08, hole);
        } else {
            float h = 0.12 + (0.24 + 0.34 * bits(c.id, 8)) * boulder(c.gap) + 0.24 * bits(c.id, 24) + 0.30 * dot(tilt, c.from);
            h = mix(bed, h, showCoarse);
            if (h > r.height) { r.stone = smoothstep(0.0, 0.05, h - r.height) * showCoarse; r.height = h; r.id = c.id; r.center = p - c.from * kCoarse; }
        }
        // El tráfico lo iguala por arriba.
        float limit = mix(0.95, 0.66, g.wear);
        if (r.height > limit) r.height = limit + (r.height - limit) * 0.25;
        // Gravilla suelta: una por celda de tres centímetros, si toca.
        vec2 cell = p / 0.030;
        uint h = cellHash(ivec2(floor(cell)), 120u);
        if (bits(h, 24) < 0.035 + 0.10 * g.loose) {
            float size = 0.0035 + 0.0045 * bits(h, 16) * bits(h, 16);
            vec2 v = (fract(cell) - 0.3 - 0.4 * vec2(bits(h, 0), bits(h, 8))) * 0.030 + (q - p) * 1.6;
            float d = max(abs(dot(v, vec2(0.8, 0.6))) * 1.15 + abs(v.y) * 0.25, length(v)) / size;
            if (d < 1.0) {
                r.height = max(r.height, 0.55 + size * 62.0 * sqrt(1.0 - d * d) * showCoarse);
                r.stone = 1.0;
                r.id = h;
                r.pebble = true;
                r.center = p - v;
            }
        }
    }
    return r;
}

// El resultado, para iluminarlo.
struct Asphalt { vec3 color; vec3 n; float rough, ao, sun; };

vec3 stoneColor(uint id) {
    float k = bits(id, 16), v = 0.62 + 0.95 * bits(texMix(id), 8) * bits(texMix(id), 16) + 0.18 * bits(id, 2);
    return v * (k < 0.34 ? vec3(0.150, 0.147, 0.142)    // basalto
              : k < 0.70 ? vec3(0.262, 0.254, 0.226)    // granito
              : k < 0.90 ? vec3(0.285, 0.248, 0.202)    // cuarcita tostada
              : k < 0.97 ? vec3(0.420, 0.400, 0.365)    // cuarzo
                         : vec3(0.235, 0.160, 0.125));  // rojiza
}
const vec3 kStoneMean = vec3(0.238, 0.224, 0.192), kDust = vec3(0.330, 0.285, 0.225);

// Lo que una piedra enseña de sí misma: la película de betún se ha ido de lo alto y de las más expuestas.
float bareness(Grain r, Ground g, vec2 p, float w) {
    float fresh = 1.0 - g.wear;
    return r.pebble ? 1.0 : r.stone * smoothstep(0.40 + 0.30 * fresh, 0.54 + 0.34 * fresh, r.height + 0.10 * (w < 0.002 ? noise2(p * 260.0, 133u) : 0.0));
}
// El color sin foto.
vec3 madeColor(Grain r, Ground g, vec2 p, float w, float bare) {
    float showCoarse = 1.0 - smoothstep(0.30, 0.95, w / kCoarse);
    vec3 bitumen = mix(vec3(0.030, 0.030, 0.032), vec3(0.112, 0.107, 0.095), g.wear) * g.tone;
    vec3 color = mix(bitumen, r.id != 0u ? stoneColor(r.id) : kStoneMean, bare);
    // De lejos, la media. Pero ni las piedras ni el betún están repartidos por igual: quedan corros de centímetros a palmos.
    float clump = fractal(p + 13.0, 0.055, 3, w, 134u) + 0.8 * fractal(p + 71.0, 0.28, 4, w, 135u);
    vec3 mean = mix(bitumen, kStoneMean, clamp(0.55 * smoothstep(0.0, 0.8, g.wear) + 0.40 * clump, 0.0, 1.0)) * (1.0 + 0.22 * clump);
    return mix(mean, color * (1.0 + 0.38 * clump), showCoarse);
}
