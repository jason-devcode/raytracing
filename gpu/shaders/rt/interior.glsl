// Interiores: escenas hechas en Blender, iluminadas sólo por sus propias luces (sin sol ni
// cielo) y con materiales físicos (metal y rugosidad). Sustituye a lighting / restir /
// materials / gi / path en la variante raytrace_interior del shader (RT_INTERIOR).
//
// Las luces son cilindros que brillan: los tubos fluorescentes lo son de verdad, y una bombilla
// o un panel se aproximan con uno corto. En vez de muestrearlos a ciegas (un tubo de 15 cm visto
// desde 10 m lo acierta un rayo de cada mil: puro grano), su luz se calcula con fórmulas:
//   - La difusa, con la integral exacta de una línea que emite (tubeDiffuse).
//   - El reflejo en una superficie rugosa, midiendo qué parte del "lóbulo" de reflexión tapa el
//     tubo (tubeCoverage): de ahí salen las estelas verticales del suelo mojado.
// Los rayos sólo averiguan si algo hace sombra. En un espejo (pintura del coche, charco liso) no
// hace falta fórmula: el rayo reflejado ve el tubo directamente.

struct Emitter {
    vec4 a;     // un extremo del eje, w = radio
    vec4 b;     // el otro, w = 0: tubo, 1: panel que sólo emite hacia dir (sin malla), 2: bombilla sin malla,
                // 3: panel que tampoco se ve en los espejos (la luz de cielo que entra por una ventana)
    vec4 color; // radiancia, w = 2 · radio · largo · luminancia (cuánta luz da en total)
    vec4 dir;   // w = (largo / 2)^2
};
layout(std430, set = 0, binding = 12) readonly buffer Emitters { Emitter emitters[]; };

bool isPanel(Emitter e) { return abs(e.b.w - 2.0) > 0.5 && e.b.w > 0.5; } // 1, o 3 (la luz de una ventana)

const float PI = 3.14159265;
const float kMirrorRoughness = 0.08; // por debajo, espejo: un rayo ve las luces mejor que la fórmula
const int kInteriorBounces = 3;
const float kWindowGlare = 0.35;
const float kDiffuseHistory = 32.0;  // fotogramas que se acumulan
const float kReflectHistory = 12.0;
// Lo que aportan los rebotes a partir del segundo, que no se trazan.
#define kBounceAmbient F.ambient.rgb
const uint kMaskNoGlass = 0xFBu;

// ---------------------------------------------------------------- dentro y fuera
//
// En el estudio se puede salir al jardín. Dentro de la habitación ilumina lo mismo que en cualquier interior: los
// paneles de las ventanas, que son la luz de cielo que entra, y los rebotes lejanos como una constante. Fuera, el
// cielo de verdad, el mismo que al aire libre (sky.glsl), al que llegan los rayos de luz indirecta que escapan.
bool hasSky() { return F.roomHi.w > 0.5; }
#ifdef RT_CITY
bool inRoom(vec3 p) { return false; }
#else
bool inRoom(vec3 p) { return !hasSky() || (all(greaterThan(p, F.roomLo.xyz)) && all(lessThan(p, F.roomHi.xyz))); }
#endif
// En los escenarios de fuera el sol vale 2; aquí, lo que diga la escena: el cielo, en la misma proporción.
float skyScale() { return physicalSky() ? F.airSunColor.w : dot(F.sunColor.rgb, vec3(0.33)) * (F.prevRight.w > 0.5 ? 1.1 : 0.55); }
vec3 skyLight(vec3 rd, bool disc) {
    hideSun = !disc;
    return hasSky() ? skyColor(normalize(vec3(rd.x, max(rd.y, 0.001), rd.z))) * skyScale() : vec3(0);
}
// El cielo como luz: sin buscar las nubes una a una, con un poco más de blanco.
vec3 skyFill(vec3 rd) {
    hideSun = true;
    if (physicalSky()) return clearAir(normalize(vec3(rd.x, max(rd.y, 0.02), rd.z))) * skyScale();
    return hasSky() ? mix(skyColorClear(normalize(vec3(rd.x, max(rd.y, 0.02), rd.z))), vec3(0.42, 0.46, 0.52), 0.35) * skyScale() : vec3(0);
}

float luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
float maxc(vec3 v) { return max(v.x, max(v.y, v.z)); }

// ---------------------------------------------------------------- superficie

// La luz de un emisor: la de las ventanas cambia con la hora.
vec3 emitted(Emitter e) { return e.b.w > 2.5 ? e.color.rgb * F.windowTint.rgb : e.color.rgb; }
// Fuera de la habitación sólo hay lámparas de noche.
bool lampsReach(bool room) { return room || F.roomLo.w > 0.5; }

struct Surface {
    vec3 p;        // punto, separado un poco de la superficie
    vec3 n;        // normal con el mapa aplicado, hacia el lado del rayo
    vec3 diffuse;  // color difuso (0 en los metales)
    vec3 f0;       // reflejo de frente
    float rough;
    vec3 emission;
    bool emitter;  // su luz ya está en la lista de emisores
    bool glass;    // f0 = tinte
    bool leaf;     // la luz la atraviesa
    vec3 flake; // pintura metalizada: el color del pigmento, que brilla por debajo del barniz
    float ao, sunlit; // lo que tapa su propio relieve: de la luz de alrededor y del sol (rt/city.glsl)
};

// Qué emisores hay que mirar desde p: todos, o en la ciudad, los de su celda.
#ifdef RT_CITY
#include "city.glsl"
#else
int lampCount(vec3 p) { return int(F.skyInfo.y); }
int lampAt(int i) { return i; }
#endif

Surface surfaceAt(Hit h, vec3 rd, float coneWidth) {
    Surface s;
    // Las mallas de Blender se ven por las dos caras.
    vec3 ng = dot(h.n, rd) > 0.0 ? -h.n : h.n;
    s.p = h.pos + ng * kEps;
    s.n = ng;
    s.emission = vec3(0);
    s.emitter = s.glass = s.leaf = false;
    s.ao = s.sunlit = 1.0;
    s.flake = vec3(0);
    vec3 base = vec3(0.6);
    vec3 f0 = vec3(-1.0);
    float metal = 0.0, specular = 1.0;
    s.rough = 0.5;
    if (h.kind != 1) { // una caja o una bola lisas (postes, cable y bombillas de las guirnaldas)
        s.emitter = h.kind == 3;
        s.emission = s.emitter ? h.albedo : vec3(0);
        s.diffuse = h.albedo;
        s.f0 = vec3(0.04);
        return s;
    }
    const int material = triangles[h.tri].material;
    if (material >= 0) {
        const float lodBase = triangles[h.tri].lodBase;
        Material m = materials[material];
        base = m.kdLayer.rgb;
        s.rough = m.pbr.x;
        metal = m.pbr.y;
        specular = m.flags.z;
        s.emission = m.emission.rgb;
        s.emitter = m.flags.x > 0.5;
        s.glass = m.emission.w > 0.5;
        s.leaf = m.flags.y > 1.5;
        float coneTerm = lodBase + log2(max(coneWidth, 1e-7) / h.scale) - log2(max(abs(dot(ng, rd)), 0.05));
        Footprint foot = footprintOf(rd, ng, h.tangent, lodBase, max(coneWidth, 1e-7), h.scale);
        vec3 uv1 = vec3(h.uv, 1.0);
        vec2 uv = vec2(dot(m.baseU.xyz, uv1), dot(m.baseV.xyz, uv1));
        // La rugosidad y la emisión usan las mismas UV que el color.
#ifdef RT_CITY
        const int made = int(m.baseU.w); // paredes, suelos y pinturas buscan ellos sus texturas
        const bool own = made == 1 || made == 3 || made == 11;
#else
        const bool own = false;
#endif
        if (own) {
#ifdef RT_CITY
            citySurface(s, base, metal, f0, h, m, rd, max(coneWidth, 1e-7), ng);
#endif
        } else {
        if (m.kdLayer.w >= 0.0) base *= sampleGrazing(m.kdLayer.w, uv, foot, m.baseU, m.baseV).rgb;
        if (m.pbr.z >= 0.0) {
            vec3 t = sampleGrazing(m.pbr.z, uv, foot, m.baseU, m.baseV).rgb;
            s.rough *= t.g;
            metal *= t.b;
        }
        if (m.pbr.w >= 0.0) s.emission *= sampleGrazing(m.pbr.w, uv, foot, m.baseU, m.baseV).rgb;
        if (m.params.y >= 0.0 && F.lightInfo.y != 0) {
            vec3 n;
            if (normalFromMap(m, uv1, coneTerm, ng, h.tangent, n) && dot(n, rd) < -0.02) s.n = n;
        }
#ifdef RT_CITY
        citySurface(s, base, metal, f0, h, m, rd, max(coneWidth, 1e-7), ng);
#endif
        }
    }
    // Lo que haya pintado encima (el rayo acaba de atravesarlo).
    for (int i = 0; i < decalCount; ++i) {
        float gap = (h.t - decalT[i]) * abs(dot(ng, rd));
        if (gap < -0.01 || gap > 0.06) continue;
        base = mix(base, decals[i].rgb, decals[i].a);
        metal *= 1.0 - decals[i].a;
        specular = mix(specular, 0.1, decals[i].a);
    }
    s.rough = clamp(s.rough, 0.0, 1.0);
    s.diffuse = base * (1.0 - metal);
    s.f0 = s.glass ? base : mix(vec3(0.04 * specular), base, metal);
    if (f0.x >= 0.0) s.f0 = f0;
    return s;
}

// Fresnel de Schlick para un espejo, y su versión integrada sobre el lóbulo de una superficie
// rugosa (la aproximación de Karis para Unreal).
vec3 fresnel(vec3 f0, float c) { return f0 + (1.0 - f0) * pow(1.0 - c, 5.0); }
vec3 roughFresnel(vec3 f0, float rough, float c) {
    if (maxc(f0) < 0.02) return f0; // casi sin brillo propio: tampoco de refilón
    vec4 r = rough * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
    float a = min(r.x * r.x, exp2(-9.28 * c)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a + r.zw;
    return f0 * ab.x + ab.y;
}

// ---------------------------------------------------------------- luz de los emisores

// Luz difusa que llega de un cilindro (irradiancia / pi, para radiancia 1): la integral de
// cos(superficie) · sen(eje) / r^2 a lo largo del eje, que tiene fórmula cerrada. Se recorta la
// parte del tubo que queda detrás de la superficie.
float tubeDiffuse(Emitter e, vec3 p, vec3 n) {
    vec3 a = e.a.xyz - p, b = e.b.xyz - p;
    float na = dot(n, a), nb = dot(n, b);
    if (na <= 0.0 && nb <= 0.0) return 0.0;
    float side = 1.0;
    if (isPanel(e)) {
        side = dot(normalize(a + b), -e.dir.xyz);
        if (side <= 0.0) return 0.0;
    }
    if (na < 0.0) a = mix(a, b, na / (na - nb));
    else if (nb < 0.0) b = mix(b, a, nb / (nb - na));
    vec3 t = b - a;
    float len = length(t), R = e.a.w;
    if (len < 1e-5) return 0.0;
    t /= len;
    float l0 = dot(a, t), l1 = dot(b, t);
    vec3 p0 = a - t * l0; // el punto del eje más cercano
    float d2 = max(dot(p0, p0), R * R), d = sqrt(d2);
    float r0 = 1.0 / (d2 + l0 * l0), r1 = 1.0 / (d2 + l1 * l1);
    float i1 = 0.5 * ((l1 * r1 - l0 * r0) / d2 + (atan(l1 / d) - atan(l0 / d)) / (d2 * d));
    float i2 = 0.5 * (r0 - r1);
    return max(2.0 * R * d * (dot(n, p0) * i1 + dot(n, t) * i2), 0.0) * side / PI;
}

// ¿Se ve el punto k (0..1) del eje del emisor desde p? El rayo se para antes de llegar a su
// propia superficie; los paneles (que no son una malla) se muestrean también a lo ancho.
bool emitterVisible(Emitter e, vec3 p, float k, float across) {
    vec3 x = mix(e.a.xyz, e.b.xyz, k);
    if (isPanel(e)) x += e.a.w * (2.0 * across - 1.0) * normalize(cross(e.b.xyz - e.a.xyz, e.dir.xyz));
    vec3 L = x - p;
    float d = length(L), tMax = d - (isPanel(e) ? 0.02 : 1.8 * e.a.w);
    return tMax <= kEps || !inShadow(p, L / d, tMax);
}

// Luz difusa directa de todos los emisores con un solo rayo de sombra: se elige uno al azar en
// proporción a lo que aporta, más o menos, y se divide entre esa probabilidad. Para elegir basta
// tratarlo como un punto en su centro (evaluar la fórmula exacta de las 26 luces del garaje en
// cada impacto costaba 3 ms por fotograma); la fórmula exacta, sólo con el elegido.
vec3 directDiffuse(vec3 p, vec3 n, inout uint seed) {
    float sum = 0.0, wy = 0.0;
    int y = -1;
    const int count = lampCount(p);
    for (int k = 0; k < count; ++k) {
        const int i = lampAt(k);
        vec3 a = emitters[i].a.xyz - p, b = emitters[i].b.xyz - p, m = 0.5 * (a + b);
        float c = max(dot(n, a), dot(n, b)); // el extremo que más asoma: si asoma algo, cuenta
        if (c <= 0.0) continue;
        if (isPanel(emitters[i]) && dot(m, emitters[i].dir.xyz) >= 0.0) continue; // un panel, de espaldas
        float d2 = dot(m, m) + emitters[i].dir.w;
        float w = emitters[i].color.w * (emitters[i].b.w > 2.5 ? luma(F.windowTint.rgb) : 1.0) * c / (d2 * sqrt(d2));
        sum += w;
        if (rand01(seed) * sum < w) { y = i; wy = w; }
    }
    if (y < 0 || sum < 1e-6) return vec3(0);
    Emitter e = emitters[y];
    float exact = tubeDiffuse(e, p, n);
    if (exact <= 0.0) return vec3(0);
    float k = rand01(seed), across = rand01(seed);
    if (dot(n, mix(e.a.xyz, e.b.xyz, k) - p) <= 0.0) // ese trozo queda detrás: el extremo que no
        k = dot(n, e.a.xyz - p) > dot(n, e.b.xyz - p) ? 0.0 : 1.0;
#ifdef RT_CITY
    return emitterVisible(e, p, k, across) ? min(emitted(e) * (exact * sum / wy), vec3(5.0)) : vec3(0); // (sin chispas de los faros)
#else
    return emitterVisible(e, p, k, across) ? emitted(e) * (exact * sum / wy) : vec3(0);
#endif
}

// Funciones de distribución del lóbulo GGX (ver tubeCoverage): la de una recta que lo cruza a
// cualquier altura, y la que queda a lo largo de esa recta.
float ggxAcross(float x) { return 0.5 * x / sqrt(1.0 + x * x); }
float ggxAlong(float z) { return (atan(z) + z / (1.0 + z * z)) / PI; }

// Qué parte del lóbulo de reflexión tapa el tubo (0..1). El lóbulo es el de GGX, alrededor de la
// dirección de espejo r y más ancho en el plano de incidencia (v) que a los lados (u): mirando de
// refilón un suelo mojado, los reflejos se estiran en vertical. Con las coordenadas divididas
// entre su anchura (sigma) es 1 / (pi (1 + x^2 + y^2)^2), y el tubo, una franja recta de
// semiancho w a distancia c del centro; las dos integrales (a lo ancho y a lo largo) tienen
// fórmula. Las colas de GGX importan: un tubo es cientos de veces más brillante que el suelo, y
// aunque sólo le toque un 1 % del lóbulo se ve (con una gaussiana salían cortes negros).
// k: un punto del eje al azar (rnd) según lo que pesa cada uno, para el rayo de sombra.
float tubeCoverage(Emitter e, vec3 p, vec3 r, vec3 u, vec3 v, vec2 sigma, float rnd, out float k) {
    k = 0.5;
    vec3 a = e.a.xyz - p, b = e.b.xyz - p;
    float side = isPanel(e) ? -dot(normalize(a + b), e.dir.xyz) : 1.0; // un panel, visto de canto, es más estrecho
    if (side <= 0.0) return 0.0;
    float za = dot(a, r), zb = dot(b, r), ka = 0.0, kb = 1.0;
    const float zMin = 0.05;
    if (za < zMin && zb < zMin) return 0.0;
    if (za < zMin) { ka = (zMin - za) / (zb - za); a = mix(a, b, ka); za = zMin; }
    else if (zb < zMin) { kb = (zMin - za) / (zb - za); b = mix(e.a.xyz - p, b, kb); zb = zMin; }
    vec2 A = vec2(dot(a, u), dot(a, v)) / (za * sigma), B = vec2(dot(b, u), dot(b, v)) / (zb * sigma);
    vec2 s = B - A;
    float len = length(s);
    s = len > 1e-5 ? s / len : vec2(1, 0);
    vec2 m = vec2(-s.y, s.x);
    // Punto de la franja más cercano al centro del lóbulo, y el radio visto desde ahí.
    float t = len > 1e-5 ? clamp(-dot(A, s) / len, 0.0, 1.0) : 0.5;
    float z = 1.0 / mix(1.0 / za, 1.0 / zb, t);
    vec2 mr = m / sigma;
    float w = e.a.w * side / z * length(mr), c = dot(A, m);
    float across = ggxAcross(c + w) - ggxAcross(c - w), q = 1.0 / sqrt(1.0 + c * c);
    if (len > 1e-5) t = clamp(t + 0.5 * tan(PI * (rnd - 0.5) * 0.95) / (q * len), 0.04, 0.96); // sin llegar a los casquillos
    k = mix(ka, kb, t * za / mix(zb, za, t)); // deshacer la perspectiva
    float along = ggxAlong(dot(B, s) * q) - ggxAlong(dot(A, s) * q);
    return max(across * along, 0.0);
}

// Las luces reflejadas en una superficie rugosa (sin el Fresnel), con un rayo de sombra.
vec3 roughHighlights(Surface s, vec3 rd, inout uint seed) {
    if (!lampsReach(inRoom(s.p))) return vec3(0);
    vec3 r = reflect(rd, s.n);
    float c = max(dot(r, s.n), 0.05);
    vec3 u = normalize(cross(s.n, r) + vec3(1e-5, 0, 0)), v = cross(r, u);
    float alpha = s.rough * s.rough;
    // La normal de las microcaras se desvía del orden de alpha; el reflejo, el doble.
    vec2 sigma = 2.0 * alpha * vec2(c, 1.0);
    float sum = 0.0, wy = 0.0, ky = 0.5, rnd = rand01(seed);
    int y = -1;
    const int count = lampCount(s.p);
    for (int q = 0; q < count; ++q) {
        const int i = lampAt(q);
        // Una ventana ilumina con más luz de la que enseña (como al revelar fotos de interiores): su brillo,
        // con la que se ve.
        float k, w = tubeCoverage(emitters[i], s.p, r, u, v, sigma, rnd, k) * luma(emitted(emitters[i])) * (emitters[i].b.w > 2.5 ? kWindowGlare : 1.0);
        if (w <= 1e-5) continue;
        sum += w;
        if (rand01(seed) * sum < w) { y = i; wy = w; ky = k; }
    }
    if (y < 0) return vec3(0);
    Emitter e = emitters[y];
#ifdef RT_CITY
    sum = min(sum, 10.0); // un destello suelto en un canto no debe quedarse parpadeando
#endif
    return emitterVisible(e, s.p, ky, 0.5) ? emitted(e) * (sum / luma(emitted(e))) : vec3(0);
}

// Las luces que no son una malla (las de Blender: paneles y focos), vistas en un espejo. Un rayo no
// choca con ellas, y sin su reflejo la pintura del coche se quedaba apagada.
vec3 lampsSeen(vec3 ro, vec3 rd, float tMax) {
    vec3 sum = vec3(0.0);
#ifndef RT_CITY // (allí cada farola tiene su malla)
    for (int i = 0; i < int(F.skyInfo.y); ++i) {
        Emitter e = emitters[i];
        if (e.b.w < 0.5 || e.b.w > 2.5) continue;
        vec3 c = 0.5 * (e.a.xyz + e.b.xyz);
        if (isPanel(e)) {
            float dn = dot(rd, e.dir.xyz);
            if (dn >= -1e-4) continue;
            float t = dot(c - ro, e.dir.xyz) / dn;
            if (t <= kEps || t >= tMax) continue;
            vec3 q = ro + rd * t - c, u = 0.5 * (e.b.xyz - e.a.xyz), v = normalize(cross(u, e.dir.xyz));
            if (abs(dot(q, u)) <= dot(u, u) && abs(dot(q, v)) <= e.a.w) sum += e.color.rgb;
        } else {
            float t = dot(c - ro, rd);
            if (t > kEps && t < tMax && length(ro + rd * t - c) < e.a.w) sum += e.color.rgb;
        }
    }
#endif
    return sum;
}

// ---------------------------------------------------------------- el sol que entra por una ventana

#ifdef RT_CITY
const float kSunReach = 900.0; // la sombra de un rascacielos
const float kHaze = 3200.0;
const float kSkyBounce = 0.15, kSkyGrey = 0.6; // las fachadas de alrededor devuelven luz casi blanca
#else
const float kSunReach = 90.0;
#endif
// Un punto al azar de su disco, y si se ve desde p. El rayo llega hasta fuera de la casa: el paisaje está
// más lejos.
// Lo que el píxel ve primero le pregunta al sol hasta tres veces desde el mismo punto (difusa, pigmento y brillo): con una basta.
int sunKnown = 0;       // 0 sin mirar, 1 se ve, 2 no
bool sunShared = false; // sólo mientras se sombrea un mismo punto
bool sunVisible(vec3 p, inout uint seed) {
    if (sunShared && sunKnown != 0) return sunKnown == 1;
    vec3 L = F.sunTime.xyz, t = normalize(vec3(L.z, 0.0, -L.x) + vec3(1e-5, 0, 0));
    float r = F.ambient.w * sqrt(rand01(seed)), a = 2.0 * PI * rand01(seed);
    bool seen = !inShadow(p, normalize(L + r * (cos(a) * t + sin(a) * cross(L, t))), kSunReach);
    if (sunShared) sunKnown = seen ? 1 : 2;
    return seen;
}
vec3 sunDiffuse(vec3 p, vec3 n, inout uint seed) {
    float c = dot(n, F.sunTime.xyz);
    return c > 0.0 && F.sunColor.r > 0.0 && sunVisible(p, seed) ? F.sunColor.rgb * c : vec3(0);
}
// Una hoja a contraluz no está en sombra: el sol la atraviesa y sale verde amarillento.
vec3 sunThrough(Surface s, inout uint seed) {
    float c = -dot(s.n, F.sunTime.xyz);
    if (!s.leaf || c <= 0.0 || F.sunColor.r <= 0.0) return vec3(0);
    // (Aquí el punto está al otro lado de la hoja; si cuenta, el de este lado da la espalda al sol y no ha preguntado.)
    return sunVisible(s.p - s.n * 0.01, seed) ? F.sunColor.rgb * c * vec3(0.62, 0.72, 0.22) : vec3(0);
}
// Su brillo en una superficie rugosa (GGX, sin el Fresnel).
vec3 sunHighlight(Surface s, vec3 rd, inout uint seed) {
    vec3 L = F.sunTime.xyz, H = normalize(L - rd);
    float nl = dot(s.n, L), nv = max(-dot(s.n, rd), 0.02), nh = max(dot(s.n, H), 0.0);
    if (nl <= 0.0 || F.sunColor.r <= 0.0) return vec3(0);
    float a = max(s.rough * s.rough, 0.004), a2 = a * a, d = nh * nh * (a2 - 1.0) + 1.0;
    float D = a2 / (PI * d * d), k = 0.5 * a, V = 0.25 / ((nl * (1.0 - k) + k) * (nv * (1.0 - k) + k));
    float w = PI * D * V * nl;
    if (w * maxc(F.sunColor.rgb) < 0.002 || !sunVisible(s.p, seed)) return vec3(0);
    return min(F.sunColor.rgb * w, vec3(40.0));
}

// ---------------------------------------------------------------- rayos secundarios

// Lo que se ve por un rayo de luz indirecta o de reflejo, sin más rebotes. seeLights: si choca
// con una luz, contarla (en un espejo) o no (si ya la contó una fórmula). Atraviesa el cristal.
vec3 secondaryLight(vec3 ro, vec3 rd, float coneWidth, bool seeLights, inout uint seed) {
    Hit g = intersectMasked(ro, rd, 0.0, kMaskNoGlass);
    vec3 lamps = seeLights ? lampsSeen(ro, rd, g.kind == -3 ? INF : g.t) : vec3(0);
    const bool room = inRoom(ro);
    if (g.kind == -3) return lamps + (seeLights ? skyLight(rd, false) : room ? vec3(0) : skyFill(rd));
#ifdef RT_CITY
    roughLook = !seeLights && !sharpLook;
    if (isSea(g)) {
        vec3 c = cityWater(g, rd, coneWidth + F.p0.z * g.t);
        return c + g.refl * seaReflection(reflect(rd, g.n), g.slopeVar) * skyScale();
    }
#endif
    Surface s = surfaceAt(g, rd, coneWidth + F.p0.z * g.t);
#ifdef RT_CITY
    roughLook = false;
#endif
    if (s.emitter) return seeLights ? s.emission + lamps : vec3(0);
    // Un rayo entre miles que choca con un faro no debe encender un píxel suelto.
    vec3 e = seeLights ? s.emission : min(s.emission, vec3(2.0));
    // De segunda mano, un metal rugoso se ve como si fuera mate.
    vec3 albedo = s.diffuse + s.f0 * s.rough;
#ifdef RT_CITY
    // Lo que choca cerca está en un rincón: a esa pared o a ese bajo de coche tampoco le llega casi cielo. Es lo que oscurece de verdad
    // los huecos; sumando el cielo entero en todas partes, todo quedaba plano.
    float open = mix(0.10, 1.0, smoothstep(0.05, 5.0, g.t));
    vec3 around = mix(cityAmbient(), vec3(luma(cityAmbient())), 0.45) * (0.55 + 0.30 * s.n.y) * open;
    return lamps + e + albedo * (sunDiffuse(s.p, s.n, seed) * 1.15 + sunThrough(s, seed) + (lampsReach(false) ? directDiffuse(s.p, s.n, seed) : vec3(0)) + around);
#endif
    if (!inRoom(s.p)) // lo que hay fuera: sol y, por aproximar, la mitad del cielo de encima
        return lamps + e + albedo * (sunDiffuse(s.p, s.n, seed) + sunThrough(s, seed) + (lampsReach(false) ? directDiffuse(s.p, s.n, seed) : vec3(0)) + skyFill(vec3(0, 1, 0)) * (0.35 + 0.25 * s.n.y)) * (room && !seeLights ? 0.0 : 1.0);
    return lamps + e + albedo * (directDiffuse(s.p, s.n, seed) + sunDiffuse(s.p, s.n, seed) + kBounceAmbient);
}

// La historia de este punto en el fotograma anterior: luz difusa (gi) y reflejo (a), del píxel
// donde estaba y sus 4 vecinos que sean la misma superficie. Cuantos más fotogramas lleva, más
// pesa el centro: al principio quita grano, y luego no emborrona las sombras.
bool history(Hit h, vec3 n, float camDist, out vec4 diffuse, out vec4 refl, out float motion) {
    diffuse = refl = vec4(0);
    motion = 0.0;
    vec2 pp;
    if (F.size.z == 4 || F.lightInfo.w == 0 || !previousPixel(h, pp)) return false;
    motion = length(pp - (vec2(gl_GlobalInvocationID.xy) + 0.5));
    ivec2 q0 = ivec2(floor(pp));
    const ivec2 kTaps[5] = ivec2[5](ivec2(0, 0), ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1));
    float wd = 0.0, wr = 0.0;
    for (int k = 0; k < 5; ++k) {
        ivec2 q = q0 + kTaps[k];
        if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, F.size.xy))) continue;
        Reservoir r = prevRes[q.y * F.size.x + q.x];
        if (r.gi.w <= 0.0 || dot(r.b.xyz, n) < 0.95 || abs(r.b.w - camDist) > 0.03 * camDist) continue;
        float w = k == 0 ? max(2.0, r.gi.w) : 1.0;
        diffuse += vec4(r.gi.rgb, r.gi.w) * w;
        wd += w;
        if (r.a.w > 0.0) {
            w = k == 0 ? 2.0 : 1.0;
            refl += r.a * w;
            wr += w;
        }
    }
    if (wd <= 0.0) return false;
    diffuse /= wd;
    if (wr > 0.0) refl /= wr;
    return true;
}

#ifdef RT_CITY
#include "city_path.glsl"
#else
// ---------------------------------------------------------------- el camino de un píxel

vec3 tracePath(vec3 rd, ivec2 pix, int sampleIndex, out Hit primary) {
    vec3 ro = F.camPos.xyz, result = vec3(0), T = vec3(1);
    float coneWidth = 0.0;
    int bounce = 0;
    uint seed = pcg(uint(pix.x) * 0x2545f491u + pcg(uint(pix.y) + pcg(uint(F.size.w) * 4u + uint(sampleIndex))));
    for (int step = 0; step < kInteriorBounces + 6; ++step) {
        Hit h = intersectMasked(ro, rd, 0.0, bounce == 0 ? 0xFFu : kMaskNoGlass);
        if (step == 0) primary = h;
        if (bounce > 0) result += T * lampsSeen(ro, rd, h.kind == -3 ? INF : h.t);
        if (h.kind == -3) { // el cielo; en un sótano no hay, y es negro
            result += T * skyLight(rd, true);
            break;
        }
        coneWidth += F.p0.z * h.t;
        Surface s = surfaceAt(h, rd, coneWidth);
        if (hasSky() && h.t > 15.0) { // el aire: lo lejano se va fundiendo con el color del horizonte
            float haze = 1.0 - exp(-(h.t - 15.0) / (physicalSky() ? 750.0 : 420.0));
            hideSun = true;
            // A esa distancia el aire dispersa la luz de todo el cielo, no sólo la del horizonte.
            vec3 air = physicalSky() ? mix(clearAir(normalize(vec3(rd.x, 0.10, rd.z))), F.airAmbient.rgb, 0.45) : horizonColor(rd);
            result += T * air * skyScale() * haze;
            T *= 1.0 - haze;
        }
        float c = clamp(-dot(rd, s.n), 0.0, 1.0);
        if (s.glass) {
            // Lámina fina: refleja según el ángulo y deja pasar el resto, teñido.
            float R = 0.04 + 0.96 * pow(1.0 - c, 5.0);
            if (maxc(T) * R > 0.003)
                result += T * R * secondaryLight(s.p, reflect(rd, s.n), coneWidth, true, seed);
            T *= (1.0 - R) * s.f0;
            if (maxc(T) < 0.002) break;
            ro = h.pos + rd * kEps;
            continue;
        }
        result += T * s.emission;
        if (s.emitter) break;

        const bool first = bounce == 0;
        const bool mirror = s.rough < kMirrorRoughness;
        vec3 Fr = mirror ? fresnel(s.f0, c) : roughFresnel(s.f0, s.rough, c);
        vec4 oldDiffuse = vec4(0), oldRefl = vec4(0);
        float camDist = length(h.pos - F.camPos.xyz), motion = 0.0;
        // La normal guardada es la de la malla: la del mapa cambia de un píxel a otro.
        vec3 ng = dot(h.n, rd) > 0.0 ? -h.n : h.n;
        bool known = first && history(h, ng, camDist, oldDiffuse, oldRefl, motion);

        // 1. Luz difusa: la directa (un rayo de sombra) y un rebote, acumuladas en el tiempo. Con
        // historia, cada bloque de 8x4 píxeles la recalcula un fotograma sí y otro no.
        vec3 E = oldDiffuse.rgb;
        float nD = oldDiffuse.w;
        const bool turn = (((pix.x >> 3) + (pix.y >> 2) + F.size.w) & 1) == 0;
        bool skip = known && nD >= 8.0 && !turn;
        if (maxc(s.diffuse) > 0.002 && !skip) {
            const bool room = inRoom(s.p);
            E = (lampsReach(room) ? directDiffuse(s.p, s.n, seed) : vec3(0)) + sunDiffuse(s.p, s.n, seed) + sunThrough(s, seed);
            if (first && F.camUp.w > 0.5) {
                vec3 t = normalize(cross(abs(s.n.y) < 0.99 ? vec3(0, 1, 0) : vec3(1, 0, 0), s.n)), b = cross(s.n, t);
                float u1 = rand01(seed), phi = 2.0 * PI * rand01(seed), r = sqrt(u1);
                vec3 dir = t * (r * cos(phi)) + b * (r * sin(phi)) + s.n * sqrt(1.0 - u1);
                E += secondaryLight(s.p, dir, coneWidth + 0.3, false, seed);
            } else {
                E += room ? kBounceAmbient : skyFill(s.n) * 0.7;
            }
            if (!room && physicalSky()) E += F.airAmbient.rgb * F.airSunColor.w * 0.16; // lo que rebota entre hojas y suelo más de una vez
            nD = known ? min(nD, kDiffuseHistory - 1.0) : 0.0;
            E = mix(oldDiffuse.rgb, E, 1.0 / (nD + 1.0));
            nD += 1.0;
        }
        result += T * s.diffuse * E;
        T *= Fr;

        // 2. Reflejo.
        vec4 newRefl = vec4(0);
        bool stop = maxc(T) < 0.002;
        if (!stop && !mirror) {
            // Los brillos anchos cambian poco al moverse la cámara: se acumulan con lo demás, que
            // su rayo de sombra tiene grano. Los estrechos se dejan como están: no dejar estela.
            const bool wide = s.rough > 0.35;
            if (!wide) result += T * (roughHighlights(s, rd, seed) + sunHighlight(s, rd, seed));
            // El resto de lo que se refleja (paredes, coche): un rayo desviado al azar por la
            // rugosidad. Con historia, también un fotograma sí y otro no (en los bloques que ese
            // fotograma no recalculan la luz difusa, para repartir el trabajo).
            if (known && oldRefl.w >= 4.0 && turn) {
                newRefl = oldRefl;
            } else {
                float u1 = rand01(seed) * 0.98; // sin el 2 % más desviado: sólo traería grano
                float r = s.rough * s.rough * sqrt(u1 / (1.0 - u1)), phi = 2.0 * PI * rand01(seed);
                vec3 t = normalize(cross(abs(s.n.y) < 0.99 ? vec3(0, 1, 0) : vec3(1, 0, 0), s.n)), b = cross(s.n, t);
                vec3 dir = reflect(rd, normalize(s.n + (t * cos(phi) + b * sin(phi)) * r));
                if (dot(dir, ng) <= 0.0) dir = reflect(dir, ng);
                vec3 L = secondaryLight(s.p, dir, coneWidth + 0.2 * s.rough, false, seed);
                if (wide) L += roughHighlights(s, rd, seed) + sunHighlight(s, rd, seed);
                float nR = known ? min(oldRefl.w, motion > 0.5 ? 5.0 : kReflectHistory - 1.0) : 0.0;
                newRefl = vec4(mix(oldRefl.rgb, L, 1.0 / (nR + 1.0)), nR + 1.0);
            }
            result += T * newRefl.rgb;
            stop = true;
        }
        if (first && F.size.z != 4)
            curRes[pix.y * F.size.x + pix.x] = Reservoir(newRefl, vec4(ng, camDist), vec4(E, max(nD, 1.0)));
        if (stop || ++bounce >= kInteriorBounces) break;
        ro = s.p;
        rd = reflect(rd, s.n);
        if (dot(rd, ng) <= 0.0) rd = reflect(rd, ng);
    }
    return result;
}
#endif
