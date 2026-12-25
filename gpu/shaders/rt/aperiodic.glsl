// Una foto repartida sobre un mosaico que nunca se repite: el de Penrose, en su versión de triángulos (los de Robinson).
//
// Una cuadrícula, o los hexágonos de relief.glsl, tienen sus piezas en fila aunque cada una lea la textura por otro sitio. Aquí no hay
// filas: por mucho que se extienda, ningún desplazamiento hace coincidir el mosaico consigo mismo.
//
// No se guarda: se calcula donde da el rayo. Se empieza en un triángulo de casi dos kilómetros y se va eligiendo en cuál de sus partes
// (dos o tres, según su forma) cae el punto, hasta uno de medio metro. Las esquinas se llevan en enteros exactos, como sumas de las raíces
// quintas de la unidad; así dos triángulos vecinos dan a la esquina que comparten el mismo número, y con él el mismo recorte.
//
// Cada esquina lleva un trozo de foto con su giro y su sitio al azar, y dentro del triángulo se funden los tres. Los recortes salen de una
// franja de la foto sin grietas: algo que se reconoce delata la copia, se ponga como se ponga. Las grietas las pone asphalt.glsl.

const float kPhi = 1.6180339887;
const int kPenroseLevels = 17;
const float kPenroseEdge = 0.50; // metros: el lado largo de los triángulos

// x + y·z + z·z² + w·z³, con z la raíz quinta de la unidad.
vec2 penrosePos(ivec4 a) {
    vec4 f = vec4(a);
    return vec2(f.x + 0.30901699 * f.y - 0.80901699 * (f.z + f.w), 0.95105652 * f.y + 0.58778525 * (f.z - f.w));
}
ivec4 timesPhi(ivec4 a) { return ivec4(a.y - a.w, a.y + a.z - a.w, a.y + a.z - a.x, a.z - a.x); }
ivec4 tenthRoot(int k) { // e^(i·pi·k/5), con k de 0 a 10
    if (k == 10) k = 0;
    int j = (k & 1) == 0 ? k / 2 : ((k + 5) / 2) % 5, s = (k & 1) == 0 ? 1 : -1;
    return j == 4 ? ivec4(-s) : s * ivec4(j == 0, j == 1, j == 2, j == 3);
}
float sideOf(vec2 p, vec2 a, vec2 b) { return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x); }

struct Patches {
    vec2 at[3];   // la esquina, en metros
    mat2 turn[3]; // de la superficie a la foto
    vec2 from[3]; // de dónde sale el recorte (en UV)
    vec3 w;
    bool acute;
};
Patches patchesAt(vec2 p) {
    float scale = pow(kPhi, -float(kPenroseLevels)) / kPenroseEdge;
    int k = int(floor(atan(p.y, p.x) * (5.0 / 3.14159265)));
    k = clamp(k < 0 ? k + 10 : k, 0, 9); // (en GLSL, % con negativos no está definido)
    ivec4 A = ivec4(0), B = tenthRoot(k), C = tenthRoot(k + 1);
    if ((k & 1) != 0) { ivec4 t = B; B = C; C = t; } // en espejo una sí y otra no: los lados comunes se parten igual
    bool acute = true;
    for (int i = 0; i < kPenroseLevels; ++i) {
        scale *= kPhi;
        vec2 q = p * scale;
        ivec4 a = timesPhi(A), b = timesPhi(B), c = timesPhi(C);
        vec2 pa = penrosePos(a), pb = penrosePos(b), pc = penrosePos(c);
        if (acute) {
            ivec4 P = a + (B - A);
            vec2 pp = penrosePos(P);
            if (sideOf(q, pc, pp) * sideOf(pb, pc, pp) >= 0.0) { A = c; B = P; C = b; }
            else { A = P; B = c; C = a; acute = false; }
        } else {
            ivec4 Q = b + (A - B), R = b + (C - B);
            vec2 pq = penrosePos(Q), pr = penrosePos(R);
            if (sideOf(q, pr, pa) * sideOf(pc, pr, pa) >= 0.0) { A = R; B = c; C = a; }
            else if (sideOf(q, pq, pr) * sideOf(pb, pq, pr) >= 0.0) { A = Q; B = R; C = b; }
            else { A = R; B = Q; C = a; acute = true; }
        }
    }
    vec2 q = p * scale, pa = penrosePos(A), pb = penrosePos(B), pc = penrosePos(C);
    float area = sideOf(pc, pa, pb);
    Patches r;
    r.acute = acute;
    r.w = clamp(vec3(sideOf(q, pb, pc), sideOf(q, pc, pa), sideOf(q, pa, pb)) / area, 0.0, 1.0);
    r.w = pow(r.w, vec3(5.0));
    r.w /= r.w.x + r.w.y + r.w.z;
    for (int i = 0; i < 3; ++i) {
        ivec4 v = i == 0 ? A : i == 1 ? B : C;
        uint h = texMix(uint(v.x) * 73856093u ^ uint(v.y) * 19349663u ^ uint(v.z) * 83492791u ^ uint(v.w) * 39916801u ^ uint(F.roomLo.y) * 7919u), h2 = texMix(h);
        float angle = float(h & 0xFFFFu) * (6.2831853 / 65536.0), c = cos(angle), s = sin(angle);
        r.at[i] = (i == 0 ? pa : i == 1 ? pb : pc) * kPenroseEdge;
        r.turn[i] = mat2(c, -s, s, c);
        r.from[i] = vec2(0.305 + 0.030 * float(h >> 16) / 65535.0, float(h2 & 0xFFFFu) / 65535.0); // la franja limpia de asphalt_02
    }
    return r;
}

float patchHeight(float layer, vec2 p, float size, float lod, Patches s) {
    float v = 0.0;
    for (int i = 0; i < 3; ++i)
        if (s.w[i] > 0.04) v += s.w[i] * textureLod(textures[nonuniformEXT(int(layer))], s.turn[i] * (p - s.at[i]) / size + s.from[i], lod).r;
    return sqrt(max(v, 0.0));
}
vec4 patchTexture(float layer, vec2 p, float size, vec2 dx, vec2 dy, Patches s, bool normal) {
    vec4 c = vec4(0.0);
    for (int i = 0; i < 3; ++i) {
        if (s.w[i] <= 0.015) continue;
        vec4 t = textureGrad(textures[nonuniformEXT(int(layer))], s.turn[i] * (p - s.at[i]) / size + s.from[i], s.turn[i] * dx / size, s.turn[i] * dy / size);
        if (normal) t = vec4((t.xy * 2.0 - 1.0) * s.turn[i], t.z * 2.0 - 1.0, 1.0); // el recorte está girado: sus normales, también
        c += s.w[i] * t;
    }
    return c / max(c.a, 1e-3);
}

// Como reliefAt() de relief.glsl, con los recortes del mosaico. p: metros, con y hacia -z.
Relief patchRelief(vec2 p, float size, float depth, vec3 rd, float cone, Patches s, float sharpen) {
    Material m = materials[int(F.roomHi.y)];
    Relief r;
    vec3 v = vec3(rd.x, -rd.z, min(rd.y, -0.02)), L = F.sunTime.xyz;
    float slant = clamp(-v.z, 0.0, 1.0);
    vec2 f = length(v.xy) > 1e-4 ? normalize(v.xy) : vec2(1, 0), dx = vec2(-f.y, f.x) * cone, dy = f * cone / max(slant, 0.08);
    float lod = log2(max(cone / size / sqrt(max(slant, 0.1)) * 2048.0, 1.0)), near = clamp(1.6 - cone * 170.0, 0.0, 1.0);
    r.sun = 1.0;
    r.height = 0.0;
    if (near > 0.0) {
        vec2 way = v.xy / max(slant, 0.16) * depth * near;
        const int kSteps = 12;
        float k = 0.0, before = 0.0, last = 1.0, at = 0.0;
        for (int i = 1; i <= kSteps; ++i) {
            k = float(i) / float(kSteps);
            at = patchHeight(m.pbr.w, p + way * k, size, lod, s);
            if (at >= 1.0 - k) break;
            last = at;
            before = k;
        }
        float a = (1.0 - before) - last, b = at - (1.0 - k);
        k = mix(before, k, clamp(a / max(a + b, 1e-4), 0.0, 1.0));
        p += way * k;
        if (L.y > 0.02 && F.sunColor.r > 0.0) {
            vec2 rise = vec2(L.x, -L.z) / max(L.y, 0.12) * depth * near;
            float base = 1.0 - k, cover = 0.0;
            for (int i = 1; i <= 7; ++i) {
                float q = float(i) / 7.0 * (1.0 - base + 0.02);
                cover = max(cover, (patchHeight(m.pbr.w, p + rise * q, size, lod, s) - base - q - 0.015) * (1.4 - 0.6 * q));
            }
            r.sun = clamp(1.0 - cover * 14.0 * near, 0.0, 1.0);
        }
        r.height = 1.0 - k;
    } else r.height = patchHeight(m.pbr.w, p, size, lod + 1.0, s);
    r.color = patchTexture(m.kdLayer.w, p, size, dx, dy, s, false).rgb;
    if (sharpen > 0.0) { // ampliada pierde contraste: se le devuelve
        vec3 soft = patchTexture(m.kdLayer.w, p, size, vec2(0.0072, 0.0), vec2(0.0, 0.0072), s, false).rgb;
        r.color = clamp(r.color + (r.color - soft) * 0.75 * sharpen, r.color * 0.45, r.color * 1.7);
    }
    vec3 arm = patchTexture(m.pbr.z, p, size, dx, dy, s, false).rgb, n = patchTexture(m.params.y, p, size, dx, dy, s, true).xyz;
    r.tilt = n.xy / max(n.z, 0.35);
    r.light = luma(r.color) / max(luma(meanColor(m.kdLayer.w)), 1e-3);
    r.rough = arm.g;
    r.ao = arm.r * mix(0.45, 1.0, smoothstep(0.0, 0.55, r.height));
    return r;
}
