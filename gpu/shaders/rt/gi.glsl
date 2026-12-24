// Iluminación global: un rebote difuso con acumulación temporal.
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// ---------------------------------------------------------------- iluminación global
//
// Un rebote difuso: desde el primer punto que ve la cámara salen kGiRays rayos en direcciones
// al azar repartidas como la luz difusa (más hacia la normal). Si chocan con algo (el suelo al
// sol, una columna, la pared que ilumina una lámpara), traen la luz directa de ese punto por
// su color: la luz que rebota. Si escapan, traen la del cielo (la "ambiente" de antes, algo más
// fuerte desde arriba). Así, bajo un techo, llega la luz que rebota del suelo soleado de
// alrededor, y los rincones se oscurecen solos (ya no hace falta la oclusión ambiental).
//
// Con 2 rayos por píxel sale mucho ruido, así que se acumula en el tiempo: se mezcla con lo que
// tenía este mismo punto en los fotogramas anteriores (reproyectado con el movimiento; si la
// superficie no coincide, se empieza de cero), hasta 16 fotogramas.
const int kGiRays = 1;
const float kGiMaxHistory = 16.0;
const float kGiSkipMinHistory = 4.0; // fotogramas acumulados antes de empezar a saltarse rayos

vec3 skyFill(vec3 dir) {
    if (physicalSky()) return clearAir(normalize(vec3(dir.x, max(dir.y, 0.02), dir.z))) * F.ambient.rgb;
    // La luz del cielo que llega por una dirección: la ambiente de siempre, más fuerte desde
    // arriba que desde el horizonte.
    vec3 fill = ambientLight() * (0.6 + 0.8 * max(dir.y, 0.0));
    // Al atardecer, la mitad del cielo por donde se va el sol es naranja.
    if (F.prevRight.w > 0.5) fill += vec3(1.1, 0.46, 0.14) * pow(max(dot(dir, F.sunTime.xyz), 0.0), 3.0);
    return fill;
}

// La historia de la luz indirecta en este punto: la del píxel donde estaba en el fotograma
// anterior y la de sus 4 vecinos en cruz, sólo de los que eran la misma superficie (normal y
// distancia parecidas: no se mezcla a través de un borde). Promediar 5 historias en vez de 1
// quita mucho grano sin lanzar más rayos; como se acumula la luz que llega y no el color, las
// texturas no se emborronan. El centro pesa más. n: cuántos fotogramas lleva acumulados.
bool giHistory(Hit h, float camDist, out vec3 hist, out float n) {
    hist = vec3(0);
    n = 0.0;
    vec2 pp;
    if (F.lightInfo.w == 0 || !previousPixel(h, pp)) return false;
    ivec2 q0 = ivec2(floor(pp));
    float wsum = 0.0;
    const ivec2 kTaps[5] = ivec2[5](ivec2(0, 0), ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1));
    for (int k = 0; k < 5; ++k) {
        ivec2 q = q0 + kTaps[k];
        if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, F.size.xy))) continue;
        Reservoir r = prevRes[q.y * F.size.x + q.x];
        if (r.gi.w <= 0.0 || dot(r.b.xyz, h.n) < 0.9 || abs(r.b.w - camDist) > 0.05 * camDist) continue;
        float wk = k == 0 ? 2.0 : 1.0;
        hist += r.gi.rgb * wk;
        wsum += wk;
        if (k == 0) n = r.gi.w;
    }
    if (wsum <= 0.0) return false;
    hist /= wsum;
    return true;
}

vec3 indirectLight(Hit h, vec3 p, ivec2 pix, int sampleIndex, float travelled, float coneWidth, float weight) {
    const bool accumulate = F.size.z != 4; // el supermuestreo x4 no tiene historia
    const float camDist = length(h.pos - F.camPos.xyz);
    vec3 hist;
    float n;
    bool hasHistory = accumulate && giHistory(h, camDist, hist, n);
    // Tablero de ajedrez en el tiempo: con historia suficiente, cada píxel lanza su rayo un
    // fotograma sí y otro no (la mitad de los píxeles cada vez), y en los demás se queda con la
    // historia reproyectada. La mitad de rayos de GI, que eran la parte más cara del valle (2-3
    // ms de 7). Donde no hay historia (bordes que se destapan al moverse) se lanza siempre.
    // Las casillas son de 8x4 píxeles, lo que ocupa un warp (32 hilos que van a la vez en la
    // GPU): con casillas de 1 píxel, la mitad de cada warp trazaba y la otra mitad esperaba, y
    // apenas se ahorraba tiempo.
    if (hasHistory && n >= kGiSkipMinHistory && (((pix.x >> 3) + (pix.y >> 2) + F.size.w) & 1) != 0) {
        curRes[pix.y * F.size.x + pix.x].gi = vec4(hist, n);
        curRes[pix.y * F.size.x + pix.x].b = vec4(h.n, camDist);
        return hist;
    }

    uint seed = pcg(uint(pix.x) * 0x2545f491u + pcg(uint(pix.y) + pcg(uint(F.size.w) * 4u + uint(sampleIndex) + 0x7f4a7c15u)));
    vec3 t = normalize(cross(abs(h.n.y) < 0.99 ? vec3(0, 1, 0) : vec3(1, 0, 0), h.n));
    vec3 b = cross(h.n, t);
    float w = weight * maxc(h.albedo); // cuánto pesa en el píxel lo que traiga cada rayo
    vec3 L = vec3(0);
    // Números "al azar" de baja discrepancia en el tiempo: cada píxel parte de un punto al azar
    // y avanza por la secuencia R2 (Roberts), que reparte los puntos de fotograma en fotograma
    // sin huecos ni repeticiones. Al acumular 16 fotogramas, la media converge mucho antes que
    // con números independientes, con los mismos rayos.
    vec2 start = vec2(rand01(seed), rand01(seed));
    for (int k = 0; k < kGiRays; ++k) {
        float i = float(F.size.w * kGiRays + k);
        vec2 u = fract(start + i * vec2(0.7548776662, 0.5698402910));
        float u1 = u.x, u2 = u.y;
        float r = sqrt(u1), phi = 6.2831853 * u2;
        vec3 dir = t * (r * cos(phi)) + b * (r * sin(phi)) + h.n * sqrt(max(0.0, 1.0 - u1));
        Hit g = intersectScene(p, dir, travelled);
        if (g.kind == -3) { L += skyFill(dir); continue; } // al cielo
        if (g.kind == 3) { L += g.albedo; continue; }       // una bombilla
        shadeSurface(g, dir, coneWidth + 0.5 * g.t);
        if (g.glass) { L += skyFill(dir) * 0.8; continue; } // a través del cristal
        vec3 gp = g.pos + g.n * (g.kind == -1 ? 0.01 : kEps);
        vec3 amb, dif;
        bool restir = F.lightInfo.z != 0;
        vec3 lit = lighting(g, gp, dir, w, !restir, amb, dif);
        if (restir) restirLights(g, gp, dir, w, pix, false, uint(16 + k), dif, lit);
        // amb (sin oclusión) aproxima los rebotes siguientes.
        L += (lit + amb + dif) * (1.0 - g.refl) + g.emission;
    }
    L /= float(kGiRays);

    // Acumulación en el tiempo: se mezcla con la historia, hasta kGiMaxHistory fotogramas.
    if (accumulate) {
        if (hasHistory) {
            n = min(max(n, 1.0), kGiMaxHistory - 1.0);
            L = mix(hist, L, 1.0 / (n + 1.0));
        } else {
            n = 0.0;
        }
        curRes[pix.y * F.size.x + pix.x].gi = vec4(L, n + 1.0);
        curRes[pix.y * F.size.x + pix.x].b = vec4(h.n, camDist);
    }
    return L;
}
