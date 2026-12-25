// El asfalto de la mezcla como un volumen: un solo relieve, en metros, con las piedras de la foto y las grietas excavadas en él. El rayo
// entra por arriba y avanza hasta chocar; desde ahí se buscan la sombra y los huecos en ese mismo relieve (relief mapping, Policarpo 2005).
//
// Evaluarlo tiene que ser barato, porque se hace decenas de veces por píxel. Lo caro se prepara una vez por rayo: qué recortes de foto
// tocan (aperiodic.glsl), qué grietas pasan cerca, como rectas, y cómo se tuerce el terreno. Lo que da carácter —bordes mellados que
// siguen a las piedras, trozos desprendidos— va en cada evaluación.

const int kEdges = 6;
struct Edges { int n; vec3 e[kEdges]; float open[kEdges]; }; // lados de la celda en que se está: normal y distancia
struct Volume {
    vec2 base;     // dónde se preparó
    mat2 bend;     // cómo se tuercen las grietas alrededor
    Patches s;
    Edges big, small;
    float layer, lod, low, amp;
    float wide, deep, crumble, fade;
};
Volume V;

// Lo que tuercen las grietas grandes. Las curvas amplias también dicen cómo se deforma alrededor; los quiebros pequeños, no hace falta.
vec2 warpWide(vec2 p, float w) { return p + vec2(fractal(p, 0.95, 2, w, 40u), fractal(p + 7.3, 0.95, 2, w, 50u)) * 0.52; }
vec2 warpFine(vec2 p, float w) {
    return vec2(fractal(p + 1.7, 0.21, 4, w, 42u), fractal(p + 5.9, 0.21, 4, w, 52u)) * 0.115 + vec2(fractal(p + 3.1, 0.045, 2, w, 55u), fractal(p + 11.7, 0.045, 2, w, 56u)) * 0.020;
}
// Los lados que pasan a menos de reach metros. Los que no se han abierto también cuentan: dicen dónde acaba la celda.
Edges edgesNear(vec2 p, float size, float amount, uint salt, float reach) {
    Edges E;
    E.n = 0;
    vec2 q = p / size;
    ivec2 b = ivec2(floor(q)), at = ivec2(0);
    vec2 f = q - vec2(b), near = vec2(0);
    float best = 9.0;
    uint id = 0u;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            uint h = cellHash(b + ivec2(x, y), salt);
            vec2 r = vec2(x, y) + 0.05 + 0.9 * vec2(bits(h, 0), bits(h, 8)) - f;
            if (dot(r, r) < best) { best = dot(r, r); near = r; id = h; at = ivec2(x, y); }
        }
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x) {
            if (x == 0 && y == 0) continue;
            uint h = cellHash(b + at + ivec2(x, y), salt);
            vec2 r = vec2(at + ivec2(x, y)) + 0.05 + 0.9 * vec2(bits(h, 0), bits(h, 8)) - f, n = normalize(r - near);
            float e = dot(0.5 * (near + r), n) * size;
            if (e > reach || E.n >= kEdges) continue;
            uint luck = texMix(id ^ h);
            E.e[E.n] = vec3(n, e);
            E.open[E.n++] = bits(luck, 4) < amount ? 0.35 + 0.65 * bits(luck, 12) : 0.0;
        }
    return E;
}
float edgeDistance(Edges E, vec2 dq, out float open) {
    float best = 1.0;
    open = 0.0;
    for (int i = 0; i < E.n; ++i) {
        float d = E.e[i].z - dot(E.e[i].xy, dq);
        if (d < best) { best = d; open = E.open[i]; }
    }
    return abs(best); // al otro lado del borde se vuelve a crecer
}

// La altura en metros: 0, la media del firme.
float ground(vec2 p, out float cutDepth) {
    float stone = (patchHeight(V.layer, vec2(p.x, -p.y), 3.0, V.lod, V.s) - V.low) * V.amp, h = stone;
    cutDepth = 0.0;
    float open, d;
    if (V.big.n > 0 && (d = edgeDistance(V.big, V.bend * (p - V.base), open)) < V.wide + 0.050 && open > 0.0) {
        // Las piedras aguantan y el betún no: donde hay una, el borde se mete en la grieta.
        float jag = 0.0034 * noise2(p * 105.0, 200u) + 0.0017 * noise2(p * 330.0, 201u), x = d + jag * (0.7 + V.crumble) + stone * 0.55, half_ = V.wide * open;
        float cut = 1.0 - smoothstep(0.30 * half_, half_ + 0.0008, x);                                                 // las paredes
        float chips = V.crumble * (1.0 - smoothstep(half_ + 0.002, half_ + 0.007 + 0.030 * V.crumble, x + 1.6 * jag)); // lo desprendido
        float sag = exp(-max(x, 0.0) / 0.013) * 0.0022, strong = smoothstep(0.0, 0.0012, half_);
        float bottom = V.deep * (0.75 + 0.25 * open) * (1.0 + 60.0 * jag); // con tierra al fondo, desigual
        cutDepth = strong * max(cut * bottom, chips * 0.0085);
        h = mix(h, h * 0.45, chips * strong) - cutDepth - sag * strong;
    }
    if (V.small.n > 0 && (d = edgeDistance(V.small, p - V.base, open)) < 0.006 && open > 0.0) {
        float x = d + 0.0016 * noise2(p * 150.0, 206u) + stone * 0.35, c = (1.0 - smoothstep(0.0002, 0.0007 + 0.0014 * open, x)) * 0.0065 * open;
        cutDepth = max(cutDepth, c);
        h -= c;
    }
    return h * V.fade;
}
float ground(vec2 p) { float c; return ground(p, c); }

float gHitY = 0.0; // a qué altura ha chocado el rayo: para la profundidad y el movimiento

Asphalt volumeAt(vec2 p, vec3 rd, float cone) {
    Material m = materials[int(F.roomHi.y)];
    float relief = F.roomHi.z, slant = max(-rd.y, 0.03), w = cone / sqrt(clamp(-rd.y, 0.05, 1.0)), close = shown(0.0030, w);
    Ground g = groundAt(p, w, false);
    // --- preparar el volumen
    V.base = p;
    V.s = patchesAt(vec2(p.x, -p.y));
    V.s.w = max(V.s.w - 0.05, 0.0); // los que casi no pesan, fuera: cada uno son decenas de lecturas
    V.s.w /= V.s.w.x + V.s.w.y + V.s.w.z;
    V.layer = m.pbr.w;
    float texels = float(textureSize(textures[nonuniformEXT(int(m.pbr.w))], 0).x);
    V.lod = log2(max(cone / 3.0 / sqrt(max(slant, 0.1)) * texels, 1.0));
    // El mapa de altura de la foto trae bultos de decímetros que no existen: sólo vale lo que sobresale de su alrededor.
    V.low = patchHeight(V.layer, vec2(p.x, -p.y), 3.0, log2(texels / 75.0), V.s);
    V.amp = 0.0115 * relief;
    V.fade = 1.0 - smoothstep(0.0022, 0.0090, w);
    float amount = F.roomLo.w, bad = smoothstep(0.10, 0.45, fractal(p + 90.0, 3.2, 4, w, 30u) + 0.35 * (amount - 0.4));
    // Una grieta no mide lo mismo en todo su largo: se abre, se cierra y a trechos se pierde.
    float along = 0.5 + 0.5 * clamp(1.5 * fractal(p + 21.0, 0.42, 3, w, 203u), -1.0, 1.0);
    V.wide = (0.0012 + 0.0125 * along * along) * smoothstep(0.10, 0.34, along + 0.30 * amount);
    V.deep = (0.009 + 0.013 * along) * min(relief, 1.4);
    V.crumble = smoothstep(0.45, 0.85, 0.5 + 0.75 * fractal(p + 66.0, 0.24, 3, w, 204u) + 0.25 * bad);
    vec2 wide0 = warpWide(p, w), q0 = wide0 + warpFine(p, w);
    const float e0 = 0.012;
    vec2 qx = (warpWide(p + vec2(e0, 0), w) - wide0) / e0, qy = (warpWide(p + vec2(0, e0), w) - wide0) / e0;
    V.bend = mat2(qx, qy);
    V.big = edgesNear(q0, 1.45, amount * 0.95, 60u, 0.045 + min(length(rd.xz) / slant * V.deep * 1.3, 0.13) + 4.0 * w);
    V.small.n = 0;
    if (bad * amount > 0.02 && w < 0.006) V.small = edgesNear(p + vec2(noise2(p * 13.0, 207u), noise2(p * 13.0 + 4.0, 208u)) * 0.020 + vec2(noise2(p * 41.0, 209u), noise2(p * 41.0 + 4.0, 210u)) * 0.006 + 3.1, 0.105, bad * amount * 0.85, 62u, 0.022 + min(length(rd.xz) / slant * 0.008, 0.05));

    // --- bajar con el rayo, de lo más alto a lo más hondo
    float cutHere = 0.0, y = 0.0, sun = 1.0, occ = 1.0;
    vec2 flat_ = p;
    if (V.fade > 0.0) {
        float top = 0.0028 * relief * V.fade, floor_ = -(V.big.n > 0 ? 0.0042 * relief + 1.35 * V.deep : V.small.n > 0 ? 0.0042 * relief + 0.0065 : 0.0042 * relief) * V.fade;
        top = min(top, F.camPos.y * 0.7);
        vec2 per = rd.xz / slant; // lo que avanza por cada metro que baja
        float reach = top - floor_, stride = clamp(length(per) * reach / 26.0, max(0.0009, 0.8 * w), 0.007); // pasos de milímetros sobre el suelo
        int steps = int(clamp(ceil(max(length(per) * reach / stride, reach / 0.0018)), 5.0, 26.0));
        float a = top, b = floor_, last = top;
        y = floor_;
        for (int i = 1; i <= steps; ++i) {
            float now = mix(top, floor_, float(i) / float(steps));
            if (ground(p - per * now) >= now) { a = last; b = now; break; }
            last = now;
            if (i == steps) { a = now; b = now; }
        }
        for (int i = 0; i < 4; ++i) { // a = libre, b = dentro
            float mid = 0.5 * (a + b);
            if (ground(p - per * mid) >= mid) b = mid;
            else a = mid;
        }
        y = b;
        p -= per * y;
        // --- la sombra: hacia el sol, por el mismo relieve
        vec3 L = F.sunTime.xyz;
        if (L.y > 0.02) {
            vec2 toSun = L.xz / max(L.y, 0.06);
            float up = top - y;
            for (int i = 1; i <= 8; ++i) {
                float t = up * pow(float(i) / 8.0, 1.6), gap = ground(p + toSun * t) - (y + t) - 0.00025;
                sun = min(sun, 1.0 - gap / (0.00035 + 0.10 * t)); // cuanto más lejos lo que tapa, más blando el borde
            }
            sun = mix(1.0, clamp(sun, 0.0, 1.0), V.fade);
        }
        // --- cuánto cielo se ve desde aquí: cuatro direcciones a dos distancias
        float blocked = 0.0;
        for (int i = 0; i < 4; ++i) {
            float ang = 1.5707963 * float(i) + 0.4;
            vec2 dir = vec2(cos(ang), sin(ang));
            float r = i % 2 == 0 ? 0.0032 : 0.0095;
            r = max(r, 1.5 * w);
            float rise = max(ground(p + dir * r) - y, 0.0) / r;
            blocked += rise / sqrt(1.0 + rise * rise);
        }
        occ = 1.0 - 0.92 * blocked / 4.0;
    }
    gHitY = y;

    // --- qué hay en ese punto
    float e = max(0.7 * w, 0.0005), cx, cy, h0 = ground(p, cutHere), hx = ground(p + vec2(e, 0), cx), hy = ground(p + vec2(0, e), cy);
    vec2 wall = (vec2(cx, cy) - cutHere) / e, slope = clamp((vec2(hx, hy) - h0) / e, -2.5, 2.5);
    float steep = clamp(length(wall) * 0.8, 0.0, 1.0);
    // En las paredes la foto se estiraría hacia abajo: se lee desplazada con la profundidad.
    vec2 at = p + (steep > 0.05 ? normalize(wall + 1e-6) * cutHere * steep : vec2(0));
    if (close > 0.0) at += (vec2(noise2(p * 430.0, 146u), noise2(p * 430.0 + 7.0, 147u)) * 0.00075 + vec2(noise2(p * 1300.0, 148u), noise2(p * 1300.0 + 7.0, 149u)) * 0.00034 * shown(0.0010, w)) * close;
    vec2 f = length(rd.xz) > 1e-4 ? normalize(vec2(rd.x, -rd.z)) : vec2(1, 0), dx = vec2(-f.y, f.x) * cone, dy = f * cone / max(slant, 0.08), uv = vec2(at.x, -at.y);
    vec3 color = patchTexture(m.kdLayer.w, uv, 3.0, dx, dy, V.s, false).rgb;
    if (close > 0.0) {
        vec3 soft = patchTexture(m.kdLayer.w, uv, 3.0, vec2(0.0072, 0.0), vec2(0.0, 0.0072), V.s, false).rgb;
        color = clamp(color + (color - soft) * 0.75 * close, color * 0.45, color * 1.7);
    }
    vec3 arm = patchTexture(m.pbr.z, uv, 3.0, dx, dy, V.s, false).rgb, nt = patchTexture(m.params.y, uv, 3.0, dx, dy, V.s, true).xyz;
    vec2 tilt = nt.xy / max(nt.z, 0.35);
    float light = luma(color) / max(luma(meanColor(m.kdLayer.w)), 1e-3);
    Asphalt a;
    a.rough = arm.g;
    // La normal: la del volumen, y de la foto lo que es más fino que él.
    a.n = normalize(vec3(-slope.x + 0.75 * tilt.x * (1.0 - steep), 1.0, -slope.y - 0.75 * tilt.y * (1.0 - steep)));
    a.sun = sun;
    a.ao = occ * mix(1.0, arm.r, 0.5);
    // Dentro de la grieta: betún viejo y, al fondo, tierra.
    float into = clamp(cutHere / max(0.55 * V.deep, 1e-4), 0.0, 1.0) * V.fade;
    color *= g.tone * mix(1.0, 0.62, into);
    vec3 earth = kDust * 0.42 * (1.0 + 0.4 * noise2(p * 240.0, 205u));
    color = mix(color, earth, smoothstep(0.75, 1.0, into) * (0.35 + 0.5 * F.roomHi.x));
    // Roto hace poco, el árido se ve limpio y más claro en los desconchones.
    float chipped = V.crumble * smoothstep(0.002, 0.006, cutHere) * (1.0 - smoothstep(0.009, 0.012, cutHere)) * V.fade;
    color *= 1.0 + 0.10 * chipped;
    // De lejos el volumen ya no se distingue: la grieta queda como una línea, en la proporción de píxel que ocupa.
    if (V.fade < 1.0 && V.big.n > 0) {
        float open, d = edgeDistance(V.big, V.bend * (p - V.base), open), hw = V.wide * open * 1.8;
        float line = open > 0.0 ? (1.0 - smoothstep(hw - 0.5 * w, hw + 0.5 * w, d)) * clamp(2.0 * hw / w, 0.0, 1.0) * (1.0 - V.fade) : 0.0;
        color *= 1.0 - 0.72 * line;
        a.sun *= 1.0 - 0.5 * line;
    }
    // Polvo en lo hondo y aceite encima.
    float lowness = clamp(0.55 - h0 / (0.0040 * relief + 1e-4) + 0.6 * (1.0 - occ), 0.0, 1.0), settled = g.dust * mix(0.10, 0.62, lowness) * (1.0 - 0.5 * steep);
    color = mix(color, kDust * 0.8, settled);
    a.rough = mix(a.rough, 0.95, settled);
    color *= 1.0 - 0.72 * g.oil;
    a.rough = mix(a.rough, 0.38, g.oil * 0.7);
    // Y lo que la foto no tiene, al acercarse.
    if (close > 0.0) {
        float stone = smoothstep(0.95, 1.35, light) * (1.0 - into);
        vec2 more;
        Close c = closeSlope(p, w, 0.0016, stone, cellHash(ivec2(floor(p / 0.006)), 145u), more);
        a.n = normalize(a.n - vec3(more.x, 0.0, more.y) * a.n.y * min(relief, 1.2));
        color *= mix(c.tint, vec3(1.0), settled * 0.5);
        a.rough = clamp(a.rough - c.gloss * (1.0 - settled), 0.16, 1.0);
        a.ao *= clamp(1.0 + c.height * 900.0 * close, 0.55, 1.08);
    }
    a.sun *= mix(0.90, 1.0, V.fade);
    a.ao *= mix(0.88, 1.0, V.fade);
    a.color = color;
    return a;
}
