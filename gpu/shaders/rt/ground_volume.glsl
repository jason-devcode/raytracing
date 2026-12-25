// El asfalto como un volumen: un solo relieve, en metros, con las piedras y las grietas excavadas en él.
//
// Las piedras salen de dos sitios. De lejos, en la mezcla, de la foto. Al acercarse la foto deja de tener bordes, así que se pasa a las
// calculadas (asphalt.glsl), que toman cada una el color que tiene la foto en su centro: nítidas y con los tonos de verdad. En el modo
// calculado son siempre ésas, con su color propio. El rayo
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
    float made;    // 0: piedras de la foto; 1: calculadas
    float relief, w;
    float bare;    // lo que era de piedra el último punto mirado
    Ground g;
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
float ground(vec2 p, bool full, out float cutDepth) {
    float stone = 0.0;
    if (V.made < 1.0) stone += (1.0 - V.made) * (patchHeight(V.layer, vec2(p.x, -p.y), 3.0, V.lod, V.s) - V.low) * V.amp;
    V.bare = 0.5;
    if (V.made > 0.0) {
        Grain r = grainAt(p, V.g, V.w, full);
        stone += V.made * (r.height - 0.57) * 0.0066 * V.relief;
        V.bare = r.stone;
    }
    float h = stone;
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
    if (V.small.n > 0 && (d = edgeDistance(V.small, p - V.base, open)) < 0.0075 && open > 0.0) {
        // Rodean las piedras, se cortan y vuelven a salir.
        float x = d + 0.0024 * noise2(p * 120.0, 206u) + 0.0009 * noise2(p * 420.0, 211u) + stone * 0.9;
        float here = clamp(0.62 + 1.1 * noise2(p * 17.0, 212u), 0.0, 1.0);
        float c = (1.0 - smoothstep(0.0001, 0.0003 + 0.0019 * open * here, x)) * 0.0062 * open * smoothstep(0.0, 0.45, here);
        cutDepth = max(cutDepth, c);
        h -= c;
    }
    return h * V.fade;
}
float ground(vec2 p) { float c; return ground(p, false, c); }

float gHitY = 0.0; // a qué altura ha chocado el rayo: para la profundidad y el movimiento

// Todo lo que se calcula una vez. nearBig, nearSmall: a qué distancia interesan las grietas.
void prepareGround(vec2 p, float w, bool photo, float nearBig, float nearSmall) {
    Material m = materials[int(F.roomHi.y)];
    float relief = F.roomHi.z;
    Ground g = groundAt(p, w);
    V.g = g;
    V.w = w;
    V.relief = relief;
    V.made = photo ? 1.0 - smoothstep(0.00045, 0.00120, w) : 1.0;
    // --- preparar el volumen
    V.base = p;
    if (photo) {
        V.s = patchesAt(vec2(p.x, -p.y));
        V.s.w = max(V.s.w - 0.05, 0.0); // los que casi no pesan, fuera: cada uno son decenas de lecturas
        V.s.w /= V.s.w.x + V.s.w.y + V.s.w.z;
        V.layer = m.pbr.w;
        float texels = float(textureSize(textures[nonuniformEXT(int(m.pbr.w))], 0).x);
        V.lod = log2(max(w / 3.0 * texels, 1.0));
        // El mapa de altura de la foto trae bultos de decímetros que no existen: sólo vale lo que sobresale de su alrededor.
        V.low = patchHeight(V.layer, vec2(p.x, -p.y), 3.0, log2(texels / 75.0), V.s);
        V.amp = 0.0115 * relief;
    }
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
    V.big = edgesNear(q0, 1.45, amount * 0.95, 60u, nearBig);
    V.small.n = 0;
    if (bad * amount > 0.02 && w < 0.006) V.small = edgesNear(p + vec2(noise2(p * 13.0, 207u), noise2(p * 13.0 + 4.0, 208u)) * 0.020 + vec2(noise2(p * 41.0, 209u), noise2(p * 41.0 + 4.0, 210u)) * 0.006 + 3.1, 0.105, bad * amount * 0.85, 62u, nearSmall);
}

// La altura, leída de lo guardado. Se empieza por el nivel que toca y, si aún no está, por el siguiente; y si no hay ninguno, se calcula.
int gLevel = 0;
float heightAt(vec2 p) {
    float h;
    for (int k = gLevel; k < min(gLevel + 4, kCacheLevels); ++k)
        if (cachedHeight(p, k, h)) return h;
    return ground(p);
}

Asphalt volumeAt(vec2 p, vec3 rd, float cone, bool photo, float dice) {
    Material m = materials[int(F.roomHi.y)];
    float relief = F.roomHi.z, slant = max(-rd.y, 0.03), w = cone / sqrt(clamp(-rd.y, 0.05, 1.0)), close = shown(0.0030, w), steepRay = length(rd.xz) / slant;
    prepareGround(p, w, photo, 0.045 + min(steepRay * 0.03, 0.13) + 4.0 * w, 0.022 + min(steepRay * 0.008, 0.05));
    Ground g = V.g;
    // Entre un nivel y el siguiente se echa a suertes: el DLSS lo promedia y no se ve el cambio.
    gLevel = int(clamp(floor(log2(w / (0.80 * kCacheFinest)) + dice), 0.0, float(kCacheLevels - 1)));
    float texel = kCacheFinest * float(1 << gLevel);

    // --- bajar con el rayo, de lo más alto a lo más hondo
    float cutHere = 0.0, y = 0.0, sun = 1.0, occ = 1.0;
    if (V.fade > 0.0) {
        float top = min(0.0036 * relief * V.fade, F.camPos.y * 0.7), floor_ = -(V.big.n > 0 ? 0.0046 * relief + 1.35 * V.deep : V.small.n > 0 ? 0.0046 * relief + 0.0065 : 0.0046 * relief) * V.fade;
        vec2 per = rd.xz / slant; // lo que avanza por cada metro que baja
        float reach = top - floor_;
        int steps = int(clamp(ceil(max(steepRay * reach / max(0.00045, 1.2 * w), reach / 0.0011)), 6.0, 48.0));
        float a = top, ga = 1.0, b = floor_, gb = -1.0;
        for (int i = 1; i <= steps; ++i) {
            float now = mix(top, floor_, float(i) / float(steps)), gap = now - heightAt(p - per * now);
            if (gap <= 0.0) { b = now; gb = gap; break; }
            a = now;
            ga = gap;
        }
        // Dónde corta exactamente: en línea recta entre los dos últimos, unas pocas veces. Partir por la mitad dejaba escalones.
        for (int i = 0; i < 5 && a - b > 0.15 * w; ++i) {
            float mid = mix(a, b, clamp(ga / (ga - gb), 0.08, 0.92)), gap = mid - heightAt(p - per * mid);
            if (gap <= 0.0) { b = mid; gb = gap; }
            else { a = mid; ga = gap; }
        }
        y = b;
        p -= per * y;
        // --- la sombra: hacia el sol, por el mismo relieve. Los primeros pasos son de una fracción de milímetro: ahí está la del grano.
        vec3 L = F.sunTime.xyz;
        if (L.y > 0.02) {
            vec2 toSun = L.xz / max(L.y, 0.06);
            float up = top - y, first = clamp(1.5 * w * L.y / max(length(L.xz), 0.05), 0.00002, 0.0005), ratio = pow(max(up / first, 1.0), 1.0 / 15.0), t = first;
            for (int i = 0; i < 16 && t <= up * 1.001; ++i) {
                float gap = heightAt(p + toSun * t) - (y + t) - 0.12 * w;
                sun = min(sun, 1.0 - gap / (0.25 * w + 0.07 * t)); // cuanto más lejos lo que tapa, más blando el borde
                t *= ratio;
            }
            sun = mix(1.0, clamp(sun, 0.0, 1.0), V.fade);
        }
        // --- cuánto cielo se ve desde aquí: el horizonte en seis direcciones, a tres distancias cada una (del grano a la piedra)
        float blocked = 0.0;
        for (int i = 0; i < 6; ++i) {
            float ang = 1.0471976 * (float(i) + dice), high = 0.0;
            vec2 dir = vec2(cos(ang), sin(ang));
            for (int k = 0; k < 3; ++k) {
                float r = max(k == 0 ? 0.0005 : k == 1 ? 0.0022 : 0.0085, (1.5 + float(k)) * w);
                high = max(high, (heightAt(p + dir * r) - y) / r);
            }
            blocked += high * high / (1.0 + high * high); // la parte del cielo que tapa un horizonte a esa altura
        }
        occ = 1.0 - 0.95 * blocked / 6.0;
    }
    gHitY = y;

    // --- qué hay en ese punto
    float e = max(0.6 * w, 0.75 * texel), h0 = y;
    vec2 slope = V.fade > 0.0 ? vec2(heightAt(p + vec2(e, 0)) - heightAt(p - vec2(e, 0)), heightAt(p + vec2(0, e)) - heightAt(p - vec2(0, e))) / (2.0 * e) : vec2(0), wall = vec2(0);
    slope *= min(1.0, 3.0 / max(length(slope), 1e-4));
    if (V.big.n + V.small.n > 0) { // cuánto de esto es grieta
        float cx, cy, d = max(0.7 * w, 0.0003);
        ground(p, false, cutHere);
        if (cutHere > 0.0) {
            ground(p + vec2(d, 0), false, cx);
            ground(p + vec2(0, d), false, cy);
            wall = (vec2(cx, cy) - cutHere) / d;
        }
    }
    float steep = smoothstep(0.7, 1.7, length(slope));
    // En las paredes la foto se estiraría hacia abajo: se lee desplazada con la profundidad.
    vec2 at = p + (cutHere > 0.0 ? normalize(wall + 1e-6) * cutHere * steep : vec2(0));
    if (close > 0.0) at += (vec2(noise2(p * 430.0, 146u), noise2(p * 430.0 + 7.0, 147u)) * 0.00075 + vec2(noise2(p * 1300.0, 148u), noise2(p * 1300.0 + 7.0, 149u)) * 0.00034 * shown(0.0010, w)) * close;
    vec2 f = length(rd.xz) > 1e-4 ? normalize(vec2(rd.x, -rd.z)) : vec2(1, 0), dx = vec2(-f.y, f.x) * cone, dy = f * cone / max(slant, 0.08), uv = vec2(at.x, -at.y);
    vec3 color = vec3(0);
    vec2 tilt = vec2(0);
    float bare = 0.0;
    Asphalt a;
    a.rough = 0.0;
    a.sun = sun;
    a.ao = occ;
    if (V.made < 1.0) {
        color = patchTexture(m.kdLayer.w, uv, 3.0, dx, dy, V.s, false).rgb;
        if (close > 0.0) {
            vec3 soft = patchTexture(m.kdLayer.w, uv, 3.0, vec2(0.0072, 0.0), vec2(0.0, 0.0072), V.s, false).rgb;
            color = clamp(color + (color - soft) * 0.75 * close, color * 0.45, color * 1.7);
        }
        bare = smoothstep(0.95, 1.35, luma(color) / max(luma(meanColor(m.kdLayer.w)), 1e-3));
        vec3 arm = patchTexture(m.pbr.z, uv, 3.0, dx, dy, V.s, false).rgb, nt = patchTexture(m.params.y, uv, 3.0, dx, dy, V.s, true).xyz;
        tilt = nt.xy / max(nt.z, 0.35) * (1.0 - V.made);
        a.rough = arm.g;
        a.ao *= mix(1.0, arm.r, 0.5 * (1.0 - V.made));
        color *= g.tone;
    }
    uint id = cellHash(ivec2(floor(p / 0.006)), 145u);
    if (V.made > 0.0) {
        Grain r = grainAt(p, g, w, true);
        float mine = bareness(r, g, p, w);
        vec3 c;
        if (photo) { // cada piedra, del color de la foto en su centro; el betún, del de alrededor
            vec3 at_ = patchTexture(m.kdLayer.w, vec2(r.center.x, -r.center.y), 3.0, vec2(0.0024, 0.0), vec2(0.0, 0.0024), V.s, false).rgb;
            vec3 wide_ = patchTexture(m.kdLayer.w, uv, 3.0, vec2(0.012, 0.0), vec2(0.0, 0.012), V.s, false).rgb;
            float push = luma(at_) / max(luma(wide_), 1e-3); // las claras, más claras: en la foto, a este tamaño, ya vienen mezcladas con el betún
            c = mix(wide_ * 0.58, at_ * clamp(push, 0.75, 1.5) * (0.88 + 0.34 * bits(r.id, 9)), mine) * g.tone;
        } else c = madeColor(r, g, p, w, mine);
        color = mix(color, c, V.made);
        bare = mix(bare, mine, V.made);
        a.rough = mix(a.rough, mix(mix(0.62, 0.90, g.wear), mix(0.80, 0.52, g.wear), mine), V.made);
        if (r.id != 0u) id = r.id;
    }
    // La normal: la del volumen, y de la foto lo que es más fino que él.
    a.n = normalize(vec3(-slope.x + 0.75 * tilt.x * (1.0 - steep), 1.0, -slope.y - 0.75 * tilt.y * (1.0 - steep)));
    // Dentro de la grieta: betún viejo y, al fondo, tierra.
    float into = clamp(cutHere / max(0.55 * V.deep, 1e-4), 0.0, 1.0) * V.fade;
    color *= mix(1.0, 0.62, into);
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
    // Y lo que sólo se ve al acercarse.
    if (close > 0.0) {
        Close c = closeUp(vec3(p.x, y, p.y), a.n, w, mix(0.0016, 0.0009, V.made), bare * (1.0 - into), id, min(relief, 1.2), steep);
        a.n = c.n;
        color *= mix(c.tint, vec3(1.0), settled * 0.45);
        a.rough = clamp(a.rough - c.gloss * (1.0 - settled), 0.16, 1.0);
            }
    a.sun *= mix(0.90, 1.0, V.fade);
    a.ao *= mix(0.88, 1.0, V.fade);
    a.color = color;
    return a;
}
