// ReSTIR DI para las luces puntuales (reservorios temporales + espaciales).
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// ---------------------------------------------------------------- ReSTIR (luces puntuales)
//
// Con todas las luces, cada píxel lanza un rayo de sombra por luz (7). ReSTIR ("Reservoir-
// based Spatio-Temporal Importance Resampling", Bitterli et al. 2020) lanza uno solo:
//
// La luz SIN sombra de todas las luces se calcula exacta (son sólo cuentas); el rayo sólo
// estima cuánta llega de verdad. En el primer impacto (con reuso) se estima la fracción que
// llega y se aplica a la suma exacta; en los reflejos (sin reuso) se resta lo que tapa la
// sombra ("variable de control"). Así, donde todas las luces se ven, el resultado es el de
// siempre, sin ruido ni siquiera de color (las luces son de colores distintos); el ruido
// sólo queda dentro de las sombras.
//
// 1. Candidatos: se elige UNA luz al azar con probabilidad proporcional a lo que aporta sin
//    sombra (p̂). W = suma(p̂) / p̂(elegida) es el peso que hace que, en promedio, f(elegida)·W
//    sea la suma de todas.
// 2. Reuso: ese "reservorio" (luz elegida, W y M = cuántas muestras resume) se combina con el
//    que tenía este mismo punto en el fotograma anterior (reproyectado con el movimiento) y
//    con los de unos píxeles vecinos, si su superficie se parece (normal y distancia). Cada uno
//    pesa p̂(su luz, aquí) · W · M. Los reservorios se guardan con W = 0 si su luz estaba
//    tapada: en una sombra, los píxeles "aprenden" qué luces les llegan y las eligen más.
// 3. Visibilidad: sólo la luz elegida lanza su rayo de sombra.
//
// El reuso usa los reservorios del fotograma anterior (los vecinos de este aún se están
// calculando), así todo cabe en un solo pase. Es la versión "con sesgo" (no se comprueba la
// visibilidad de las muestras ajenas desde aquí): en una sombra que se mueve, durante unos
// fotogramas se nota algo de retraso. M se limita a 20 para que la historia no pese demasiado.
const float kRestirMaxM = 20.0;
// Vecinos del reuso espacial (además del mismo punto en el fotograma anterior) y su radio.
const int kRestirNeighbors = 2;
const float kRestirRadius = 4.0;

// Píxel (continuo) donde se veía este punto en el fotograma anterior.
bool previousPixel(Hit h, out vec2 prevPx) {
    vec3 prevWorld = h.pos;
    if (h.kind >= 0) { // objeto que se mueve: el mismo punto con la transformación anterior
        Obj o = objs[h.obj];
        vec4 op = vec4(h.objPos, 1.0);
        prevWorld = vec3(dot(o.prev0, op), dot(o.prev1, op), dot(o.prev2, op));
    }
    return projectDir(prevWorld - F.prevPos.xyz, F.prevFwd.xyz, F.prevRight.xyz, F.prevUp.xyz, F.prevPos.w,
                      F.prevFwd.w, prevPx);
}

// reuse = false (reflejos): sólo el paso 1 y el rayo, sin reuso ni reservorio guardado; salt
// distingue los números al azar de cada rebote.
void restirLights(Hit h, vec3 p, vec3 rd, float weight, ivec2 pix, bool reuse, uint salt, inout vec3 diffuse,
                  inout vec3 col) {
    uint seed = pcg(uint(pix.x) * 0x9e3779b9u + pcg(uint(pix.y) + pcg(uint(F.size.w) * 8u + salt + 0x51ed27u)));
    vec3 Ld, dif, spec;
    float dist;
    // 1. Candidatos: todas las luces de la celda, una elegida con probabilidad ∝ p̂.
    int y = -1;
    float wSum = 0.0, pY = 0.0, M = 1.0; // todas las luces juntas cuentan como una muestra
    vec3 allDif = vec3(0), allSpec = vec3(0); // la luz de todas, sin sombra
    uint first, count;
    lightCell(p, first, count);
    for (uint k = 0u; k < count; ++k) {
        int i = int(lightGrid[first + k]);
        if (!pointLight(i, h, p, rd, Ld, dist, dif, spec)) continue;
        allDif += dif;
        allSpec += spec;
        float pi = maxc(dif + spec);
        wSum += pi;
        if (rand01(seed) * wSum < pi) { y = i; pY = pi; }
    }
    const float camDist = length(h.pos - F.camPos.xyz);
    const float sumP = wSum; // p̂ de todas las luces juntas, sin sombra
    // Ninguna luz llega aquí (lejos de la plataforma): no hay nada que estimar ni que reusar.
    if (wSum * weight <= kInvisible) {
        if (reuse) {
            curRes[pix.y * F.size.x + pix.x].a = vec4(-1, 0, 0, 0);
            curRes[pix.y * F.size.x + pix.x].b = vec4(h.n, camDist);
        }
        diffuse += allDif;
        col += allSpec;
        return;
    }
    // 2. Reuso: el mismo punto en el fotograma anterior y 4 vecinos a menos de 12 píxeles.
    vec2 pp;
    if (reuse && F.lightInfo.w != 0 && previousPixel(h, pp)) {
        for (int k = 0; k < kRestirNeighbors + 1; ++k) {
            vec2 q = pp;
            if (k > 0) {
                float a = 6.2831853 * rand01(seed), r = kRestirRadius * sqrt(rand01(seed));
                q += vec2(cos(a), sin(a)) * r;
            }
            ivec2 qi = ivec2(floor(q));
            if (any(lessThan(qi, ivec2(0))) || any(greaterThanEqual(qi, F.size.xy))) continue;
            Reservoir r = prevRes[qi.y * F.size.x + qi.x];
            if (r.a.z <= 0.0 || dot(r.b.xyz, h.n) < 0.9 || abs(r.b.w - camDist) > 0.1 * camDist) continue;
            int li = int(r.a.x);
            float pq = pointLight(li, h, p, rd, Ld, dist, dif, spec) ? maxc(dif + spec) : 0.0;
            float mq = min(r.a.z, kRestirMaxM);
            float wq = pq * r.a.y * mq;
            wSum += wq;
            M += mq;
            if (wq > 0.0 && rand01(seed) * wSum < wq) { y = li; pY = pq; }
        }
    }
    // 3. Un solo rayo de sombra, a la luz elegida.
    float W = 0.0;
    if (y >= 0 && pY > 0.0) {
        float w = wSum / (M * pY);
        pointLight(y, h, p, rd, Ld, dist, dif, spec);
        bool hidden = maxc(dif + spec) * w * weight > kInvisible && inShadow(p, Ld, dist); // si no se notaría, ni se mira
        if (!reuse) {
            // Reflejos (una sola muestra, sin reuso): si está tapada se resta lo que tapa. Sin
            // sesgo: en promedio se resta exactamente la luz que tapan las sombras.
            if (hidden) {
                allDif = max(allDif - dif * w, vec3(0));
                allSpec = max(allSpec - spec * w, vec3(0));
            }
        } else {
            // Primer impacto, con reuso: ReSTIR estima qué FRACCIÓN de la luz llega
            // (p̂(y)·W·visible / suma de p̂), y se aplica a la luz exacta de todas: así no hay
            // ruido de color y, donde todo se ve, la fracción es 1. El reservorio se guarda con
            // W = 0 si la luz está tapada (como en el ReSTIR original): los vecinos y el
            // fotograma siguiente reusan sobre todo luces que se ven.
            W = hidden ? 0.0 : w;
            float visible = pY * W / max(sumP, 1e-12);
            allDif *= visible;
            allSpec *= visible;
        }
    }
    diffuse += allDif;
    col += allSpec;
    if (reuse)
    {
        curRes[pix.y * F.size.x + pix.x].a = vec4(float(y), W, min(M, kRestirMaxM), 0.0);
        curRes[pix.y * F.size.x + pix.x].b = vec4(h.n, camDist);
    }
}
