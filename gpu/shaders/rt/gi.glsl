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

vec3 skyFill(vec3 dir) {
    // La luz del cielo que llega por una dirección: la ambiente de siempre, más fuerte desde
    // arriba que desde el horizonte.
    vec3 ambient = mix(vec3(0.17, 0.22, 0.32), vec3(0.03, 0.035, 0.06), F.sunColor.w);
    return ambient * (0.6 + 0.8 * max(dir.y, 0.0));
}

vec3 indirectLight(Hit h, vec3 p, ivec2 pix, int sampleIndex, float travelled, float coneWidth, float weight) {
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

    // Acumulación en el tiempo (sólo con 1 rayo por píxel; el supermuestreo x4 no tiene historia).
    if (F.size.z != 4) {
        const float camDist = length(h.pos - F.camPos.xyz);
        float n = 0.0;
        vec2 pp;
        if (F.lightInfo.w != 0 && previousPixel(h, pp)) {
            // La historia del píxel donde estaba este punto y de sus 4 vecinos en cruz, sólo de
            // los que eran la misma superficie (normal y distancia parecidas: no se mezcla a
            // través de un borde). Promediar 5 historias en vez de 1 quita mucho grano sin lanzar
            // más rayos; como se acumula la luz que llega y no el color, las texturas no se
            // emborronan. El centro pesa más.
            ivec2 q0 = ivec2(floor(pp));
            vec3 hist = vec3(0);
            float wsum = 0.0, nCenter = 0.0;
            const ivec2 kTaps[5] = ivec2[5](ivec2(0, 0), ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1));
            for (int k = 0; k < 5; ++k) {
                    int dx = kTaps[k].x, dy = kTaps[k].y;
                    ivec2 q = q0 + kTaps[k];
                    if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, F.size.xy))) continue;
                    Reservoir r = prevRes[q.y * F.size.x + q.x];
                    if (r.gi.w <= 0.0 || dot(r.b.xyz, h.n) < 0.9 || abs(r.b.w - camDist) > 0.05 * camDist) continue;
                    float wk = (dx == 0 && dy == 0) ? 2.0 : 1.0;
                    hist += r.gi.rgb * wk;
                    wsum += wk;
                    if (dx == 0 && dy == 0) nCenter = r.gi.w;
                }
            if (wsum > 0.0) {
                n = min(max(nCenter, 1.0), kGiMaxHistory - 1.0);
                L = mix(hist / wsum, L, 1.0 / (n + 1.0));
            }
        }
        curRes[pix.y * F.size.x + pix.x].gi = vec4(L, n + 1.0);
        curRes[pix.y * F.size.x + pix.x].b = vec4(h.n, camDist);
    }
    return L;
}
