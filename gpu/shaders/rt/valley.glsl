// Escenario del valle: terreno por campo de alturas, pasto y briznas.
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// ---------------------------------------------------------------- escenario 1: el valle
//
// F.camRight.w = escenario (0 el mar, 1 el valle). En el valle el suelo no es el mar sino un
// prado: un campo de alturas (llano en el centro, colinas alrededor) que se traza igual que
// el mar, con pasos seguros: en cada paso se avanza lo que falta para tocarlo dividido por lo
// rápido que puede acercarse (la pendiente máxima del terreno), así que nunca se lo salta.
bool isValley() { return F.camRight.w > 0.5; }

float valleyHeight(vec2 p) { // la misma fórmula que valleyHeight() de renderer.cpp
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
    h.albedo = col;
    h.refl = 0.0;
    // La normal, inclinada hacia arriba: en un césped denso cada brizna recibe la luz en parte
    // como el conjunto (una superficie suave), pero conserva algo de su propio sombreado.
    vec3 n = dot(h.n, rd) > 0.0 ? -h.n : h.n;
    h.n = normalize(n + vec3(0.0, 0.9, 0.0));
}
