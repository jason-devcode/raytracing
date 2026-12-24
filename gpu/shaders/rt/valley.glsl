// Escenario del valle: terreno por campo de alturas, pasto y briznas.
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// ---------------------------------------------------------------- escenario 1: el valle
//
// F.camRight.w = escenario (0 el mar, 1 el valle). En el valle el suelo no es el mar sino un
// prado: un campo de alturas (llano en el centro, colinas alrededor) que se traza igual que
// el mar, con pasos seguros: en cada paso se avanza lo que falta para tocarlo dividido por lo
// rápido que puede acercarse (la pendiente máxima del terreno), así que nunca se lo salta.
bool isValley() { return F.camRight.w > 0.5; } // también el parque: suelo de hierba y no mar
bool isPark() { return F.camRight.w > 2.5; }

// Escenario 3: el parque del pabellón. Llano, con los parterres que rodean el edificio algo más altos,
// colinas al fondo y una carretera que pasa por delante. Las mismas fórmulas que en
// scenario_pavilion.cpp.
const float kRoadHalf = 3.2, kPathX = -9.6, kPathHalf = 3.3;
float roadCenter(float x) { return 33.0 + 0.004 * x * x; }
float parkHeight(vec2 p) {
    float road = abs(p.y - roadCenter(p.x));
    float left = (1.0 - smoothstep(-20.5, -15.0, p.x)) * 0.6;
    float right = smoothstep(-5.5, -3.0, p.x) * (0.5 + (0.85 * smoothstep(-15.0, 8.0, p.y) - 0.35) * smoothstep(12.0, 18.0, p.x));
    float beds = (left + right) * (1.0 - smoothstep(25.0, 29.5, p.y));
    float r = length(vec2(p.x, p.y - clamp(p.y, 0.0, 30.0)));
    float hills = 4.0 + 2.5 * sin(p.x * 0.035 + 0.7) * sin(p.y * 0.029 + 1.9);
    return beds + smoothstep(42.0, 90.0, r) * smoothstep(5.0, 32.0, road) * hills;
}

float valleyHeight(vec2 p) { // la misma fórmula que valleyHeight() de scenario_valley.cpp
    if (isPark()) return parkHeight(p);
    float r = length(p);
    float rim = smoothstep(14.0, 70.0, r);                                         // del llano a las colinas
    float hills = 5.0 + 3.0 * sin(p.x * 0.035 + 0.7) * sin(p.y * 0.029 + 1.9);    // lomas de 2 a 8 de alto
    float roll = 0.45 * sin(p.x * 0.11 + 0.3) * sin(p.y * 0.09 + 1.1);            // ondulación del prado
    return rim * hills + smoothstep(8.0, 20.0, r) * (roll + 0.45);
}
const float kValleyTop = 9.5;   // nada del terreno pasa de aquí
const float kValleySlope = 0.9; // pendiente máxima (suma de las de cada término)

bool intersectTerrain(vec3 ro, vec3 rd, float tMax, out float tHit) {
    tHit = INF;
    float t = 0.0;
    if (ro.y > kValleyTop) {
        if (rd.y >= 0.0) return false;
        t = (kValleyTop - ro.y) / rd.y;
    }
    float approach = max(-rd.y + kValleySlope * length(rd.xz), 1e-3);
    float tEnd = min(tMax, 600.0);
    for (int i = 0; i < 160 && t < tEnd; ++i) {
        vec3 q = ro + rd * t;
        float gap = q.y - valleyHeight(q.xz);
        if (gap < 0.002 + 0.0015 * t) { // lo bastante cerca (más tolerancia a lo lejos)
            tHit = t;
            return t > kEps && t < tMax;
        }
        if (rd.y >= 0.0 && q.y > kValleyTop) return false; // sube y ya está por encima de todo
        t += gap / approach;
    }
    return false;
}

// El césped del parque: menos saturado que el prado del valle, que es de anuncio.
vec3 parkGreen(vec3 c) { return mix(vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), c, 0.62) * vec3(1.15, 0.92, 0.95); }

// El suelo del parque donde no hay césped: la carretera con sus bordillos, el camino de losas y la
// tierra con mantillo de los parterres.
void shadePark(inout Hit h, float coneWidth) {
    vec2 p = h.pos.xz;
    float w = coneWidth * 1.5; // borde tan suave como el píxel
    float grain = fbm(vec3(p * 9.0, 1.0), coneWidth * 9.0), blotch = fbm(vec3(p * 0.5, 6.0), coneWidth * 0.5);
    float slope = 0.008 * p.x, d = (p.y - roadCenter(p.x)) / sqrt(1.0 + slope * slope); // distancia al eje
    // Parterres: junto al edificio, bajo los arbustos.
    float bed = step(kPathX, p.x) * (1.0 - smoothstep(17.4, 18.4, p.x)) * smoothstep(0.0, 1.0, p.y) * step(d, 0.0);
    bed = max(bed, smoothstep(-17.6, -16.6, p.x) * step(p.x, kPathX) * smoothstep(14.0, 15.0, p.y) * step(d, 0.0));
    h.albedo = mix(h.albedo, vec3(0.075, 0.042, 0.024) * (0.4 + 1.2 * grain), bed);
    // El camino: losas a matajunta, cada una de un tono, con la junta hundida.
    float path = (1.0 - smoothstep(kPathHalf - w, kPathHalf + w, abs(p.x - kPathX))) * step(0.0, p.y) * step(d, 0.0);
    if (path > 0.0) {
        const vec2 tile = vec2(0.62, 0.40);
        vec2 q = p / tile;
        q.x += 0.5 * mod(floor(q.y), 2.0) + 0.23 * floor(q.y);
        vec2 e = min(fract(q), 1.0 - fract(q)) * tile;
        float joint = mix(1.0 - smoothstep(0.008, 0.018 + w, min(e.x, e.y)), 0.05, clamp(w * 6.0 - 0.3, 0.0, 1.0));
        uint t = texMix(uint(int(floor(q.x))) * 0x8da6b343u ^ uint(int(floor(q.y))) * 0xd8163841u);
        float tone = float(t & 255u) / 255.0, hue = float((t >> 8) & 255u) / 255.0;
        vec3 stone = mix(vec3(0.235, 0.185, 0.140), vec3(0.185, 0.170, 0.160), hue) * (0.7 + 0.5 * tone) * (0.75 + 0.5 * grain);
        h.albedo = mix(h.albedo, mix(stone, vec3(0.07, 0.062, 0.055), joint), path);
    }
    // La carretera: asfalto con áridos, algo más claro y gastado por donde pisan las ruedas.
    float curb = 1.0 - smoothstep(kRoadHalf + 0.22 - w, kRoadHalf + 0.22 + w, abs(d));
    float road = 1.0 - smoothstep(kRoadHalf - w, kRoadHalf + w, abs(d));
    float worn = exp(-pow((abs(abs(d) - 1.6) - 0.8) / 0.35, 2.0));
    vec3 asphalt = vec3(0.050, 0.050, 0.054) * (0.55 + 0.7 * grain + 0.35 * blotch + 0.2 * worn);
    h.albedo = mix(h.albedo, vec3(0.30, 0.29, 0.27) * (0.7 + 0.5 * grain), curb);
    h.albedo = mix(h.albedo, asphalt, road);
}

// Pasto: verde vivo con manchas más oscuras y más claras (ruido filtrado con el ray cone) y la
// normal de la pendiente del terreno.
void shadeGrass(inout Hit h, vec3 rd, float coneWidth) {
    float e = 0.05 + coneWidth;
    float hx = valleyHeight(h.pos.xz + vec2(e, 0)) - valleyHeight(h.pos.xz - vec2(e, 0));
    float hz = valleyHeight(h.pos.xz + vec2(0, e)) - valleyHeight(h.pos.xz - vec2(0, e));
    h.n = normalize(vec3(-hx, 2.0 * e, -hz));
    float big = fbm(vec3(h.pos.xz * 0.07, 0.5), coneWidth * 0.07);
    float fine = fbm(vec3(h.pos.xz * 0.9, 3.0), coneWidth * 0.9);
    // Cerca (donde hay briznas), lo que asoma entre ellas es su base, en sombra: más oscuro (si
    // fuera más claro, los huecos se verían como manchas). Lejos (de 55 a 90, donde las briznas
    // se desvanecen y más allá), el color medio del césped con la misma variación a gran escala
    // que las briznas (shadeBlade), para que no se note dónde acaban.
    vec3 deep = vec3(0.025, 0.10, 0.014), fresh = vec3(0.05, 0.17, 0.022);
    vec3 nearCol = mix(deep, fresh, smoothstep(0.3, 0.7, big)) * (0.8 + 0.4 * fine);
    float patchy = valueNoise(vec3(h.pos.xz * 0.11, 2.0)), dry = valueNoise(vec3(h.pos.xz * 0.035, 7.0));
    vec3 farCol = vec3(0.075, 0.25, 0.03) * (0.72 + 0.5 * patchy);
    farCol = mix(farCol, farCol * vec3(1.25, 1.05, 0.55), smoothstep(0.55, 0.85, dry) * 0.6);
    // Un prado visto de lejos no es liso: hay matas, sombras pequeñas entre ellas y zonas más o
    // menos densas. Grano a varias escalas (filtrado con el ray cone: hasta lo que cabe en un
    // píxel) y relieve de matas: comparar el ruido aquí y un poco más hacia el sol, y oscurecer
    // el lado de la mata que no lo mira (como un relieve), sin lanzar rayos.
    vec2 q = h.pos.xz * 1.6;
    float clumps = fbm(vec3(q, 4.0), coneWidth * 1.6);
    vec2 toSun = normalize(F.sunTime.xz + vec2(1e-4)) * 0.35;
    float relief = clumps - fbm(vec3(q + toSun, 4.0), coneWidth * 1.6);
    // El ruido fractal apenas se aleja de 0.5: se estira (x3) para que tenga el contraste de un
    // prado de verdad (cada píxel mezcla huecos oscuros entre matas y puntas al sol).
    float g = clamp((clumps - 0.5) * 3.0, -1.0, 1.0);
    farCol *= (1.0 + 0.4 * g) * clamp(1.0 + 4.0 * relief, 0.45, 1.45);
    float far = smoothstep(80.0, 130.0, length(h.pos.xz - F.camPos.xz));
    h.albedo = mix(nearCol, farCol, far);
    h.refl = 0.02;
    if (isPark()) {
        h.albedo = parkGreen(h.albedo);
        shadePark(h, coneWidth);
        h.refl = 0.0; // piedra, tierra y asfalto secos: ni un reflejo de espejo
    }
}

// Árboles y arbustos (material 7, ver foliage.h). Una hoja a contraluz no está en sombra: la luz del
// sol la atraviesa y sale verde amarillenta. Se ilumina entonces por la cara de atrás, con ese color.
void shadeLeaf(inout Hit h, vec3 rd) {
    uint seed = objs[h.obj].info.y;
    if (dot(h.n, rd) > 0.0) h.n = -h.n;
    h.refl = 0.0;
    if (h.uv.y < -0.5) { // corteza
        h.albedo = vec3(0.10, 0.075, 0.055) * (0.55 + 0.9 * valueNoise(h.pos * vec3(16.0, 3.0, 16.0)));
        return;
    }
    float r = fract(h.uv.x * 7.31), tree = float(texMix(seed) & 255u) / 255.0;
    bool petal = h.uv.y > 1.5;
    if (h.uv.y > 2.5) {
        h.albedo = vec3(0.62, 0.47, 0.30) * (0.7 + 0.5 * r); // espiga
    } else if (petal) {
        uint c = texMix(seed + 5u) % 4u;
        h.albedo = c == 0u ? vec3(0.80, 0.78, 0.74) : c == 1u ? vec3(0.62, 0.16, 0.30) : c == 2u ? vec3(0.36, 0.20, 0.55) : vec3(0.72, 0.36, 0.44);
    } else {
        h.albedo = mix(vec3(0.055, 0.125, 0.020), vec3(0.165, 0.275, 0.042), 0.25 + 0.55 * r) * (0.8 + 0.4 * h.uv.y);
        h.albedo *= mix(vec3(0.85, 0.95, 1.0), vec3(1.25, 1.08, 0.75), tree); // unos más azulados, otros más amarillos
    }
    if (dot(h.n, F.sunTime.xyz) < 0.0) {
        h.n = -h.n;
        h.albedo *= petal ? vec3(0.7) : vec3(1.15, 1.05, 0.45);
    }
}

// Brizna de pasto (material 5): de verde oscuro en la base (donde casi no llega la luz) a
// verde amarillento en la punta, y cada brizna algo distinta (más clara, más oscura, alguna
// seca). Es una lámina sin grosor: la normal mira hacia el rayo y se inclina hacia arriba,
// porque las briznas reales están curvadas y reciben luz de todo el cielo.
void shadeBlade(inout Hit h, vec3 rd) {
    float v = clamp(h.uv.y, 0.0, 1.0); // 0 en la base, 1 en la punta
    uint hh = texMix(uint(h.tri) * 0x9e3779b9u ^ objs[h.obj].info.y);
    float r1 = float(hh & 255u) / 255.0, r2 = float((hh >> 8) & 255u) / 255.0;
    // Césped: verde natural (no lima), más oscuro en la base, con algo de variación entre
    // briznas y, sobre todo, a gran escala: zonas más claras, más oscuras y algo amarillentas
    // (ruido según la posición en el mundo), como en un césped de verdad. Eso además disimula
    // que los parches se repiten.
    const vec3 base = vec3(0.025, 0.10, 0.012), mid = vec3(0.065, 0.24, 0.028), tip = vec3(0.13, 0.36, 0.045);
    vec3 col = v < 0.5 ? mix(base, mid, v * 2.0) : mix(mid, tip, v * 2.0 - 1.0);
    col *= 0.85 + 0.3 * r1;
    col *= mix(vec3(1.0), vec3(1.1, 1.0, 0.75), r2 * 0.5);
    float patchy = valueNoise(vec3(h.pos.xz * 0.11, 2.0)), dry = valueNoise(vec3(h.pos.xz * 0.035, 7.0));
    col *= 0.72 + 0.5 * patchy;
    col = mix(col, col * vec3(1.25, 1.05, 0.55), smoothstep(0.55, 0.85, dry) * 0.6);
    h.albedo = isPark() ? parkGreen(col) : col;
    h.refl = 0.0;
    // La normal, inclinada hacia arriba: en un césped denso cada brizna recibe la luz en parte
    // como el conjunto (una superficie suave), pero conserva algo de su propio sombreado.
    vec3 n = dot(h.n, rd) > 0.0 ? -h.n : h.n;
    h.n = normalize(n + vec3(0.0, 0.9, 0.0));
}
