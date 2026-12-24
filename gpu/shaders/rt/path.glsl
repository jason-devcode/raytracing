// El camino completo de un píxel: rebotes, cristal, refracción, burbujas.
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// El reflejo en un vidrio. Si es débil (de frente, un vidrio refleja ~4 %), basta el color del
// cielo en esa dirección: es casi lo único que se distingue en un reflejo tan tenue, y ahorra
// un rayo por cada vidrio que se atraviesa. Si es fuerte (en los bordes), se traza de verdad.
vec3 glassReflection(vec3 ro, vec3 rd, float R, float travelled, float coneWidth, float weight, ivec2 pix,
                     uint salt) {
    if (R < 0.12) return skyColorClear(rd);
    return shadeOnce(ro, rd, travelled, coneWidth, weight, pix, salt);
}

// Un camino completo: rayo desde la cámara en la dirección rd, con sus rebotes.
// Devuelve el color (lineal) y el impacto primario (para la profundidad y los motion vectors).
//
// Cristal: es una lámina fina, así que el rayo lo atraviesa sin desviarse (sin refracción).
// Una parte de la luz se refleja según el ángulo (Fresnel: poco de frente, casi todo de
// refilón) con un rayo aparte; el resto sigue a través, con el tinte del cristal. Atravesar
// un cristal no cuenta como rebote.
vec3 tracePath(vec3 rd, ivec2 pix, int sampleIndex, out Hit primary) {
    vec3 ro = F.camPos.xyz;
    vec3 result = vec3(0), throughput = vec3(1);
    float coneWidth = 0.0, coneSpread = F.p0.z, travelled = 0.0;
    int bounce = 0;

    for (int step = 0; step < kMaxBounces + 12; ++step) { // atravesar cristales no cuenta como rebote
        Hit h = intersectScene(ro, rd, travelled);
        if (step == 0) primary = h;
        if (h.kind == -3) {
            result += throughput * skyColor(rd);
            break;
        }
        if (h.kind == 3) { // bombilla: emite luz (su "albedo" es el color emitido)
            result += throughput * bulbLight(h, rd);
            break;
        }
        coneWidth += coneSpread * h.t;
        travelled += h.t;
        shadeSurface(h, rd, coneWidth);
        if (h.glass) {
            bool entering = dot(h.n, rd) < 0.0;
            vec3 nf = entering ? h.n : -h.n; // la cara que mira al rayo
            float c = clamp(-dot(rd, nf), 0.0, 1.0);
            uint mat = objs[h.obj].info.z;
            if (mat == 8u) { // la llama: no tapa ni refleja, sólo añade luz
                float r = objs[h.obj].extra.x, L = entering ? 2.0 * r * c : h.t;
                vec3 from = entering ? h.pos : ro;
                result += throughput * flame(from, rd, L, entering ? h.pos - h.n * r : h.pos - h.n * r, r, pix);
                ro = from + rd * (L + 2.0 * kEps);
                travelled += entering ? L : 0.0;
                continue;
            }
            bool optical = mat == 4u || mat == 6u;
            if (mat == 6u || (mat == 4u && h.kind != 0)) {
                // Vidrio macizo: cuarzo (material 4) o gota de vidrio de color (material 6, que
                // guarda su absorción σ en albedo). Al salir, lo que absorbió por el camino dentro
                // (el rayo salió del punto de entrada, así que h.t es lo que recorrió dentro).
                vec3 sigma = mat == 6u ? objs[h.obj].albedoRefl.rgb : kCrystalAbsorb;
                if (!entering) throughput *= exp(-sigma * h.t);
                float ior = mat == 6u ? 1.5 : kCrystalIor;
                float eta = entering ? 1.0 / ior : ior;
                float sinT2 = eta * eta * (1.0 - c * c);
                if (sinT2 >= 1.0) {
                    // Reflexión interna total: desde dentro, con mucha inclinación, la luz no
                    // sale y rebota (los destellos de las aristas de un cristal de verdad).
                    rd = reflect(rd, nf);
                    ro = h.pos + nf * kEps;
                    continue;
                }
                float cosT = sqrt(1.0 - sinT2);
                float R = fresnelDielectric(c, cosT, eta);
                // El reflejo exterior, con un rayo aparte; el interior (al salir) se pierde.
                if (entering && bounce < kMaxBounces - 1)
                    result += throughput * R * glassReflection(h.pos + nf * kEps, reflect(rd, nf), R, travelled, coneWidth,
                                                               maxc(throughput) * R, pix, uint(step) + 16u);
                throughput *= 1.0 - R;
                rd = refract(rd, nf, eta); // la ley de Snell
                ro = h.pos - nf * kEps;
                if (entering && mat == 6u && h.kind == 0) {
                    // Gota (esfera): la salida no hace falta buscarla recorriendo la escena. La
                    // cuerda mide 2·r·cos(ángulo con la normal hacia dentro), y en una esfera el
                    // rayo siempre puede salir (el ángulo de salida es el de entrada: no hay
                    // reflexión interna total). Absorción, Fresnel de salida y Snell de vuelta.
                    float r = objs[h.obj].extra.x;
                    vec3 center = h.pos - h.n * r;
                    float L = 2.0 * r * max(dot(rd, -h.n), 0.0);
                    vec3 exitP = h.pos + rd * L, exitN = normalize(exitP - center);
                    throughput *= exp(-sigma * L);
                    float c2 = clamp(dot(rd, exitN), 0.0, 1.0); // con la normal de salida (hacia fuera)
                    float s2 = ior * ior * (1.0 - c2 * c2);
                    if (s2 < 1.0) {
                        float cT2 = sqrt(1.0 - s2);
                        throughput *= 1.0 - fresnelDielectric(c2, cT2, ior);
                        rd = refract(rd, -exitN, ior);
                    }
                    ro = exitP + exitN * kEps;
                    travelled += L;
                }
                continue;
            }
            if (optical) {
                // Burbuja de jabón: película fina. No desvía la luz (es finísima): lo que no
                // refleja (por canal, según el grosor y el ángulo) sigue recto.
                vec3 Rv = thinFilmReflectance(c, bubbleThickness(normalize(h.objPos), objs[h.obj].info.y));
                // El reflejo, con un rayo aparte, sólo donde se ve: en el centro de la burbuja la
                // película apenas refleja (y donde es muy fina, nada).
                if (bounce < kMaxBounces - 1 && maxc(throughput * Rv) > 0.012)
                    result += throughput * Rv * glassReflection(h.pos + nf * kEps, reflect(rd, nf), maxc(Rv), travelled,
                                                                coneWidth, maxc(throughput * Rv), pix, uint(step) + 16u);
                throughput *= 1.0 - Rv;
                ro = h.pos - nf * kEps;
                if (entering) {
                    // La cara de atrás de la burbuja está en línea recta, a 2·r·cos: se aplica
                    // aquí (su reflejo, que va hacia dentro y vuelve a salir por delante, con el
                    // color del cielo) sin volver a recorrer la escena.
                    float r = objs[h.obj].extra.x;
                    vec3 center = h.pos - h.n * r;
                    float L = 2.0 * r * c;
                    vec3 exitP = h.pos + rd * L, exitN = normalize(exitP - center);
                    float cb = clamp(dot(rd, exitN), 0.0, 1.0);
                    vec3 Rb = thinFilmReflectance(cb, bubbleThickness(normalize(exitP - center), objs[h.obj].info.y));
                    result += throughput * Rb * skyColorClear(reflect(rd, -exitN));
                    throughput *= 1.0 - Rb;
                    ro = exitP + exitN * kEps;
                    travelled += L;
                }
                continue;
            }
            // Cristal fino del coche: lámina sin refracción, Schlick con el 4 % de frente.
            float R = 0.04 + 0.96 * pow(1.0 - c, 5.0);
            if (bounce < kMaxBounces - 1)
                result += throughput * R * glassReflection(h.pos + nf * kEps, reflect(rd, nf), R, travelled, coneWidth,
                                                           maxc(throughput) * R, pix, uint(step) + 16u);
            throughput *= (1.0 - R) * h.albedo;
            ro = h.pos - nf * kEps; // al otro lado del cristal
            continue;
        }
        vec3 p = h.pos + h.n * (h.kind == -1 ? 0.01 : kEps);
        // Bruma hacia el color del cielo.
        const bool sea = isSea(h);
        float fog = sea ? seaHaze(h.t) : fogAmount(h.t);
        // En el mar, los objetos del límite de visión no se pintan de bruma (eso borraba el
        // horizonte entero): se vuelven transparentes y se ve el mar o el cielo que hay detrás.
        const bool fading = !isValley() && h.kind >= 0 && fog > 0.0;
        // De lejos el reflejo es el de una zona de cielo, no el de un punto (seaReflection).
        float far = sea ? smoothstep(6.0, 70.0, h.t) : 0.0;
        // Y donde apenas refleja (mirando hacia abajo, un 3 %) no compensa un rayo: el mismo atajo.
        if (sea) far = max(far, 1.0 - smoothstep(0.035, 0.065, h.refl));
        if (sea) {
            // Los destellos del sol, si no hay nada que lo tape.
            vec3 glitter = sunGlitter(h, rd);
            if (maxc(glitter * throughput) > 0.003 && !inShadow(p, F.sunTime.xyz, INF)) result += throughput * glitter * (1.0 - fog);
        }
        float weight = maxc(throughput) * (1.0 - h.refl) * (1.0 - fog);
        vec3 amb, dif;
        // Con ReSTIR, las luces puntuales con un solo rayo de sombra: en el primer impacto con
        // reuso entre píxeles y fotogramas; en los reflejos, sin.
        bool restir = F.lightInfo.z != 0;
        vec3 lit = lighting(h, p, rd, weight, !restir, amb, dif);
        if (restir) restirLights(h, p, rd, weight, pix, bounce == 0, uint(bounce), dif, lit);
        if (bounce == 0 && F.camUp.w > 0.5 && h.kind != -1 && maxc(h.albedo) * weight > kInvisible) {
            // Iluminación global: la luz que llega rebotada (y la del cielo) en vez de la
            // ambiente constante y la oclusión ambiental (que ya va incluida: lo que tapa el
            // cielo ya no deja pasar su luz). En el mar no: casi no difunde luz.
            lit += dif + h.albedo * indirectLight(h, p, pix, sampleIndex, travelled, coneWidth, weight);
        } else {
            // Oclusión ambiental sólo en el primer impacto (en los reflejos apenas se notaría),
            // y sólo si puede cambiar el píxel: en algo casi negro o tapado por la niebla, no.
            float ao = 1.0;
            if (bounce == 0 && F.p1.w > 0.5 && maxc(amb + 0.5 * dif) * weight > kInvisible)
                ao = ambientOcclusion(p, h.n, pix, sampleIndex);
            lit += amb * ao + dif * mix(1.0, ao, 0.5);
        }
        // El color de la bruma (8 lecturas de la textura del cielo) sólo si hay bruma.
        if (fading) {
            vec3 c = (lit + h.emission) * (1.0 - h.refl) + skyColorClear(reflect(rd, h.n)) * h.refl;
            result += throughput * c * (1.0 - fog);
            throughput *= fog;
            if (maxc(throughput) < 0.01) break;
            ro = h.pos + rd * (2.0 * h.radius); // al otro lado del objeto
            continue;
        }
        vec3 haze = fog > 0.0 ? fogColor(rd) * fog : vec3(0);
        result += throughput * ((lit + h.emission) * ((1.0 - h.refl) * (1.0 - fog)) + haze);
        throughput *= h.refl * (1.0 - fog);
        if (far > 0.0) {
            result += throughput * far * seaReflection(reflect(rd, h.n), h.slopeVar);
            throughput *= 1.0 - far;
            if (far > 0.98) break;
        }
        if (h.refl < 0.01 || ++bounce >= kMaxBounces) break;
        if (h.kind == 0 || h.kind == 1) coneSpread += 2.0 * coneWidth / h.radius; // espejo convexo: el cono se abre
        ro = p;
        rd = reflect(rd, h.coat ? h.nRefl : h.n);
        // Una ola vista de refilón puede mandar el reflejo hacia abajo; en la realidad rebota en la
        // siguiente y acaba en el cielo. Sin esto salían rayas negras a lo lejos.
        if (sea) {
            rd.y = abs(rd.y);
            hideSun = true; // el reflejo del sol ya está en sunGlitter
        }
    }
    return result;
}
