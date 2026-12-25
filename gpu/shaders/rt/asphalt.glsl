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
struct Close {
    float height; // en metros
    vec3 tint;    // por cuánto se multiplica el color
    float gloss;  // cuánto más pulido
};
// Cuánto se ve ya algo de este tamaño.
float shown(float size, float w) { return 1.0 - smoothstep(0.22, 0.60, w / size); }

// from: por qué tamaño empieza (lo mayor ya lo pone otro). stone: 1 piedra, 0 betún.
Close closeUp(vec2 p, float w, float from, float stone, uint id) {
    Close c = Close(0.0, vec3(1.0), 0.0);
    // Rugosidad de todas las escalas: la misma cuesta en cada una, como en una rotura de verdad.
    vec2 q = p;
    float size = from;
    for (int i = 0; i < 10; ++i) {
        float s = shown(size, w);
        if (s <= 0.0) break;
        float n = noise2(q / size, 150u + uint(i));
        // En la piedra partida hay escalones y aristas; en el betún, todo es más redondo.
        n = mix(n, abs(n) * 2.0 - 0.55, 0.45 * stone);
        c.height += s * size * mix(0.115, 0.095, stone) * n;
        c.tint *= 1.0 + s * 0.055 * n;
        q = mat2(0.8, -0.6, 0.6, 0.8) * q + 0.37;
        size *= 0.44;
    }
    if (stone > 0.01) {
        // Los cristales del mineral, y entre ellos otros menores. Van soldados: no hay surcos, se distinguen por su tono, por la cara que
        // enseñan al partirse la piedra y porque alguno brilla.
        float grain = 0.00075 * (0.7 + 0.8 * bits(id, 6));
        for (int k = 0; k < 3; ++k) {
            float s = shown(grain, w) * stone;
            if (s <= 0.0) break;
            vec2 bent = p + vec2(noise2(p / grain * 1.3, 190u + uint(k)), noise2(p / grain * 1.3 + 8.0, 193u + uint(k))) * grain * 0.42;
            Stone m = stoneAt(bent / grain * vec2(1.0, 0.72 + 0.5 * bits(id, 14)), 170u + uint(k));
            float v = bits(m.id, 8), kind = bits(m.id, 24);
            vec3 tone = kind < 0.20 ? vec3(0.36, 0.34, 0.33)                       // mica o piroxeno: oscuro
                      : kind < 0.62 ? vec3(1.02, 1.0, 0.98) * (0.72 + 0.50 * v)    // feldespato
                      : vec3(1.26, 1.24, 1.18) * (0.88 + 0.42 * v);                // cuarzo
            c.tint *= mix(vec3(1.0), tone, s * (k == 0 ? 0.80 : 0.45));
            c.height += s * grain * 0.16 * dot(vec2(bits(m.id, 4), bits(m.id, 12)) - 0.5, m.from);
            c.gloss += s * (kind < 0.10 ? 0.45 : kind > 0.80 ? 0.25 : 0.0) * (k == 0 ? 1.0 : 0.5);
            grain *= 0.23;
        }
    }
    if (stone < 0.99) {
        // El betún lleva arena fina pegada, burbujas y, más de cerca, polvo mineral.
        float grain = 0.00095;
        for (int k = 0; k < 3; ++k) {
            float s = shown(grain, w) * (1.0 - stone);
            if (s <= 0.0) break;
            Stone m = stoneAt(p / grain + 3.3, 180u + uint(k));
            // Unos asoman del todo y de otros sólo se ve la punta.
            float kind = bits(m.id, 24), dome = smoothstep(0.75 * bits(m.id, 16), 0.45 + 0.75 * bits(m.id, 16), m.gap + 0.35 * noise2(p / grain * 1.7, 196u));
            if (kind < 0.34) { // un grano
                c.height += s * grain * (0.10 + 0.22 * bits(m.id, 2)) * dome;
                c.tint *= mix(vec3(1.0), vec3(1.55, 1.48, 1.34) * (0.6 + 0.9 * bits(m.id, 8)), s * dome * 0.75);
            } else if (kind > 0.90) { // un poro
                c.height -= s * grain * 0.45 * dome;
                c.tint *= 1.0 - 0.50 * s * dome;
            }
            grain *= 0.27;
        }
    }
    return c;
}
// Lo mismo, con la pendiente (cuánto sube por metro) en xy.
Close closeSlope(vec2 p, float w, float from, float stone, uint id, out vec2 slope) {
    float e = max(w * 0.6, 3e-6);
    Close c = closeUp(p, w, from, stone, id);
    slope = clamp(vec2(closeUp(p + vec2(e, 0), w, from, stone, id).height, closeUp(p + vec2(0, e), w, from, stone, id).height) - c.height, -1.3 * e, 1.3 * e) / e;
    return c;
}

// Lo que cambia despacio: se calcula una vez por rayo.
struct Ground {
    float wear;        // 0 recién hecho, 1 muy gastado
    float loose;       // cuántas piedras han saltado
    float dust, oil;
    float tone;
    float crack;       // distancia al centro de la grieta más cercana, en metros...
    vec2 crackAway;    // ... hacia dónde crece
    float crackHalf;   // ... y su media anchura
};

// Distancia al borde entre celdas (en metros) y si ese borde se ha abierto.
float crackNet(vec2 p, float size, float amount, uint salt, out float open) {
    vec2 q = p / size;
    ivec2 b = ivec2(floor(q));
    vec2 f = q - vec2(b), near = vec2(0);
    float best = 9.0;
    uint id = 0u;
    ivec2 at = ivec2(0);
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            uint h = cellHash(b + ivec2(x, y), salt);
            vec2 r = vec2(x, y) + 0.1 + 0.8 * vec2(bits(h, 0), bits(h, 8)) - f;
            if (dot(r, r) < best) { best = dot(r, r); near = r; id = h; at = ivec2(x, y); }
        }
    float edge = 9.0;
    open = 0.0;
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x) {
            if (x == 0 && y == 0) continue;
            uint h = cellHash(b + at + ivec2(x, y), salt);
            vec2 r = vec2(at + ivec2(x, y)) + 0.1 + 0.8 * vec2(bits(h, 0), bits(h, 8)) - f;
            float e = dot(0.5 * (near + r), normalize(r - near));
            if (e < edge) {
                edge = e;
                float luck = bits(texMix(id ^ h), 4); // el mismo para las dos celdas
                open = luck < amount ? 0.45 + 0.55 * bits(texMix(id ^ h), 12) : 0.0;
            }
        }
    return edge * size;
}

float crackAt(vec2 p, float w, float damage, out float halfWidth) {
    // El trazo: curvas amplias, quiebros de centímetros y el borde roto entre piedra y piedra.
    vec2 q = p + vec2(fractal(p, 0.9, 5, w, 40u), fractal(p + 7.3, 0.9, 5, w, 50u)) * 0.34;
    float amount = F.roomLo.w, open, open2 = 0.0;
    float d = crackNet(q, 1.5, amount * 1.15, 60u, open);
    halfWidth = open * (0.0022 + 0.0055 * smoothstep(-0.5, 0.6, noise2(p * 4.0, 61u)));
    if (damage > 0.02) {
        float d2 = crackNet(q * vec2(1.0, 1.12) + 3.1, 0.135, damage, 62u, open2);
        float h2 = open2 * 0.0013;
        if (d2 - h2 < d - halfWidth && open2 > 0.0) { d = d2; halfWidth = h2; }
    }
    return halfWidth > 0.0 ? d : 1.0;
}

Ground groundAt(vec2 p, float w, bool cracks) { // cracks: con las grietas (el volumen de la mezcla pone las suyas)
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
    g.crack = 1.0;
    g.crackHalf = 0.0;
    g.crackAway = vec2(0);
    if (!cracks) return g;
    float hw, hx;
    g.crack = crackAt(p, w, bad * F.roomLo.w, g.crackHalf);
    const float e = 0.0015;
    g.crackAway = g.crack < 0.03 ? vec2(crackAt(p + vec2(e, 0), w, bad * F.roomLo.w, hx), crackAt(p + vec2(0, e), w, bad * F.roomLo.w, hw)) - g.crack : vec2(0);
    g.crackAway = clamp(g.crackAway / e, -1.0, 1.0);
    return g;
}

// La altura, de 0 (lo hondo de una grieta) a 1, y de qué está hecho ese punto.
struct Grain {
    float height;
    float stone;  // 1: la piedra; 0: el betún
    uint id;
    bool pebble;
    float shade;  // lo hondo que está respecto a lo que lo rodea
};
// El perfil de una piedra: redondeado hacia el borde y casi plano arriba. Dónde asoma lo decide el betún, que le llega más o menos arriba,
// así que ninguna enseña el contorno recto de su celda.
float boulder(float gap) { float g = 1.0 - clamp(gap * 1.25, 0.0, 1.0); return 1.0 - g * g * g; }

// full: con el detalle más fino. Al bajar por el relieve y al buscar sombras no hace falta, y es lo que más se repite.
Grain grainAt(vec2 p, vec2 origin, Ground g, float w, bool full) {
    Grain r;
    float showCoarse = 1.0 - smoothstep(0.35, 1.1, w / kCoarse), showFine = 1.0 - smoothstep(0.35, 1.1, w / kFine), showSand = full ? 1.0 - smoothstep(0.35, 1.0, w / kSand) : 0.0;
    // Los contornos, torcidos a la escala de media piedra y mellados a la del grano.
    vec2 q = p + vec2(noise2(p * 210.0, 90u), noise2(p * 210.0 + 9.0, 91u)) * 0.0011;
    if (full && w < 0.0009) q += vec2(noise2(p * 760.0, 98u), noise2(p * 760.0 + 5.0, 99u)) * 0.00032;
    float bed = 0.47 + (0.075 * noise2(p * 95.0, 92u) + 0.05 * noise2(p * 34.0, 89u)) * showCoarse;
    if (full && w < 0.0010) bed += 0.040 * noise2(p * 700.0, 93u) + 0.026 * noise2(p * 1700.0, 94u);
    r.height = bed;
    r.stone = 0.0;
    r.id = 0u;
    r.pebble = false;
    if (showSand > 0.0) {
        Stone f = stoneAt(q / kSand, 105u);
        float h = mix(bed, 0.30 + (0.14 + 0.13 * bits(f.id, 8)) * boulder(f.gap) + 0.05 * bits(f.id, 24), showSand);
        if (h > r.height) { r.stone = smoothstep(0.0, 0.05, h - r.height) * showSand; r.height = h; r.id = f.id; }
    }
    if (showFine > 0.0) {
        Stone f = stoneAt(q / kFine, 100u);
        vec2 tilt = vec2(bits(f.id, 4), bits(f.id, 12)) - 0.5;
        float h = mix(bed, 0.24 + (0.22 + 0.22 * bits(f.id, 8)) * boulder(f.gap) + 0.10 * bits(f.id, 24) + 0.18 * dot(tilt, f.from), showFine);
        if (h > r.height) { r.stone = smoothstep(0.0, 0.05, h - r.height) * showFine; r.height = h; r.id = f.id; }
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
            if (full && w < 0.0010) h += (0.020 * noise2(p * 640.0, 95u) + 0.013 * noise2(p * 1900.0, 96u)) * (1.0 - 0.5 * g.wear);
            h = mix(bed, h, showCoarse);
            if (h > r.height) { r.stone = smoothstep(0.0, 0.05, h - r.height) * showCoarse; r.height = h; r.id = c.id; }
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
            }
        }
    }
    // La grieta: a sus lados el firme se hunde un poco y el borde está mellado.
    if (g.crackHalf > 0.0) {
        float d = g.crack + dot(g.crackAway, q - origin);
        float lip = 1.0 - smoothstep(g.crackHalf, g.crackHalf + 0.008, d);
        float inside = (1.0 - smoothstep(g.crackHalf * 0.55 - 0.5 * w, g.crackHalf + 0.5 * w + 0.0004, d)) * clamp(g.crackHalf * 2.0 / max(w, 1e-5), 0.0, 1.0); // más fina que el píxel: en proporción
        r.height = mix(r.height - 0.12 * lip, 0.02 + 0.06 * noise2(p * 300.0, 97u), inside);
        r.stone *= 1.0 - inside;
        r.shade = inside;
    } else r.shade = 0.0;
    return r;
}

// El resultado, para iluminarlo.
struct Asphalt { vec3 color; vec3 n; float rough, ao, sun; };

vec3 stoneColor(uint id, vec2 p, float w) {
    float k = bits(id, 16), v = 0.62 + 0.95 * bits(texMix(id), 8) * bits(texMix(id), 16) + 0.18 * bits(id, 2);
    vec3 c = k < 0.34 ? vec3(0.150, 0.147, 0.142)   // basalto
           : k < 0.70 ? vec3(0.262, 0.254, 0.226)   // granito
           : k < 0.90 ? vec3(0.285, 0.248, 0.202)   // cuarcita tostada
           : k < 0.97 ? vec3(0.420, 0.400, 0.365)   // cuarzo
                      : vec3(0.235, 0.160, 0.125);  // rojiza
    if (w < 0.0009) { // los cristales del mineral
        float g = noise2(p * 1500.0, 130u) + 0.6 * noise2(p * 3700.0, 131u);
        c *= 1.0 + (k < 0.42 ? 0.18 : 0.42) * clamp(g, -1.0, 1.0) * (1.0 - smoothstep(0.0004, 0.0009, w));
    }
    return c * v;
}
const vec3 kStoneMean = vec3(0.238, 0.224, 0.192), kDust = vec3(0.330, 0.285, 0.225);

Asphalt asphaltAt(vec2 p, vec3 rd, float w) {
    Ground g = groundAt(p, w, true);
    float relief = F.roomHi.z, depth = kDepth * relief, near = 1.0 - smoothstep(0.0010, 0.0026, w);
    vec2 origin = p;
    Asphalt a;
    a.sun = 1.0;
    // Bajar por el relieve con el rayo.
    if (near > 0.0 && depth > 0.0) {
        vec2 way = rd.xz / max(-rd.y, 0.14) * depth * near;
        const int kSteps = 9;
        float k = 0.0, before = 0.0;
        for (int i = 1; i <= kSteps; ++i) { // (la altura va de 0 a 1, con la gravilla algo más)
            k = float(i) / float(kSteps);
            if (grainAt(p + way * (k - 0.25), origin, g, w, false).height >= 1.25 - 1.25 * k) break;
            before = k;
        }
        for (int i = 0; i < 3; ++i) { // afinar partiendo por la mitad
            float m = 0.5 * (before + k);
            if (grainAt(p + way * (m - 0.25), origin, g, w, false).height >= 1.25 - 1.25 * m) k = m;
            else before = m;
        }
        p += way * (k - 0.25);
    }
    Grain here = grainAt(p, origin, g, w, true);
    if (near > 0.0 && depth > 0.0) {
        vec3 L = F.sunTime.xyz;
        if (L.y > 0.02) {
            vec2 rise = L.xz / max(L.y, 0.10) * depth * near;
            float cover = 0.0, left = 1.22 - here.height;
            for (int i = 1; i <= 5; ++i) {
                float t = float(i * i) / 25.0 * left; // más juntos al principio: las sombras de contacto
                cover = max(cover, (grainAt(p + rise * t, origin, g, w, false).height - here.height - t - 0.012) / (0.03 + 0.25 * t));
            }
            a.sun = 1.0 - clamp(cover, 0.0, 1.0) * near;
        }
    }
    // La normal, de la propia altura.
    float e = clamp(w * 0.6, 0.00012, 0.004);
    float hx = grainAt(p + vec2(e, 0), origin, g, w, true).height, hz = grainAt(p + vec2(0, e), origin, g, w, true).height;
    vec2 slope = clamp(vec2(hx - here.height, hz - here.height) * depth / e, -1.6, 1.6);
    // ... y de lo que sólo se ve de cerca.
    Close near2 = Close(0.0, vec3(1.0), 0.0);
    if (shown(0.00095, w) > 0.0) {
        vec2 more;
        near2 = closeSlope(p, w, 0.00055, here.stone, here.id, more);
        slope += more * relief;
    }
    a.n = normalize(vec3(-slope.x, 1.0, -slope.y));

    // De qué color es.
    float showCoarse = 1.0 - smoothstep(0.30, 0.95, w / kCoarse), fresh = 1.0 - g.wear;
    vec3 bitumen = mix(vec3(0.030, 0.030, 0.032), vec3(0.112, 0.107, 0.095), g.wear) * g.tone;
    if (w < 0.001) bitumen *= 1.0 + 0.25 * noise2(p * 1100.0, 132u);
    // La película de betún se ha ido de lo alto y de las piedras más expuestas.
    float bare = here.stone * smoothstep(0.40 + 0.30 * fresh, 0.54 + 0.34 * fresh, here.height + 0.10 * (w < 0.002 ? noise2(p * 260.0, 133u) : 0.0));
    if (here.pebble) bare = 1.0;
    vec3 stone = here.id != 0u ? stoneColor(here.id, p, w) : kStoneMean;
    a.color = mix(bitumen, stone, bare);
    // De lejos, la media. Pero ni las piedras ni el betún están repartidos por igual: quedan corros de centímetros a palmos.
    float clump = fractal(p + 13.0, 0.055, 3, w, 134u) + 0.8 * fractal(p + 71.0, 0.28, 4, w, 135u);
    vec3 mean = mix(bitumen, kStoneMean, clamp(0.55 * smoothstep(0.0, 0.8, g.wear) + 0.40 * clump, 0.0, 1.0)) * (1.0 + 0.22 * clump);
    a.color = mix(mean, a.color * (1.0 + 0.38 * clump), showCoarse);
    a.rough = mix(mix(0.62, 0.90, g.wear), mix(0.80, 0.52, g.wear), bare);
    // El polvo se posa en lo hondo y no aguanta en lo alto.
    float low = 1.0 - smoothstep(0.34, 0.66, here.height), settled = g.dust * mix(0.38, mix(0.14, 1.0, low), showCoarse) * (1.0 - here.shade * 0.35);
    a.color = mix(a.color, kDust * (0.85 + 0.3 * g.tone - 0.3), settled * 0.72);
    a.rough = mix(a.rough, 0.95, settled);
    a.color *= 1.0 - 0.72 * g.oil;
    a.rough = mix(a.rough, 0.38, g.oil * 0.7);
    a.color *= mix(near2.tint, vec3(1.0), settled * 0.35);
    a.rough = clamp(a.rough - near2.gloss * (1.0 - settled), 0.16, 1.0);
    // Al fondo de los huecos llega menos cielo.
    a.ao = mix(0.80, mix(0.30, 1.0, smoothstep(0.10, 0.74, here.height)), max(showCoarse, here.shade));
    a.color *= 1.0 - 0.55 * here.shade;
    if (showCoarse < 1.0) a.sun *= mix(0.84, 1.0, showCoarse); // las sombras que ya no se distinguen también oscurecen
    return a;
}
