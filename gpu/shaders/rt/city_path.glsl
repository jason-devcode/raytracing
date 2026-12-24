// El camino de un píxel en la ciudad. Hace lo mismo que el de interior.glsl, con dos diferencias: el sol y el cielo de fondo se
// calculan en cada fotograma en vez de promediarse (así el relieve se ve entero), y todos los rayos secundarios pasan por un único
// bucle: cada llamada de más a secondaryLight() es otra copia de todas las superficies en el programa, y compilarlo se eternizaba.

const float kWideShine = 0.35;

vec3 tracePath(vec3 rd, ivec2 pix, int sampleIndex, out Hit primary) {
    vec3 ro = F.camPos.xyz, result = vec3(0), T = vec3(1);
    float coneWidth = 0.0;
    int bounce = 0;
    uint seed = pcg(uint(pix.x) * 0x2545f491u + pcg(uint(pix.y) + pcg(uint(F.size.w) * 4u + uint(sampleIndex))));
    for (int step = 0; step < kInteriorBounces + 6; ++step) {
        const bool first0 = bounce == 0;
        Hit h = intersectMasked(ro, rd, 0.0, first0 ? 0xFFu : kMaskNoGlass);
        if (step == 0) primary = h;
        if (h.kind == -3) {
            result += T * skyLight(rd, first0); // (el sol en un reflejo se pinta aparte: su disco es más fino que un píxel)
            break;
        }
        coneWidth += F.p0.z * h.t;
        const bool first = bounce == 0, sea = isSea(h);
        Surface s;
        vec3 water = vec3(0);
        float waterRefl = 0.0;
        if (sea) {
            water = cityWater(h, rd, coneWidth);
            waterRefl = h.refl;
            s.p = h.pos + vec3(0, 0.02, 0);
            s.n = h.n;
            s.glass = s.emitter = false;
        } else {
            closeLook = first;
            s = surfaceAt(h, rd, coneWidth);
            closeLook = false;
        }
        if (h.t > 15.0) { // el aire: lo lejano se va fundiendo con el color del horizonte
            float haze = 1.0 - exp(-(h.t - 15.0) / (physicalSky() ? kHaze : 420.0));
            hideSun = true;
            // A esa distancia el aire dispersa la luz de todo el cielo, no sólo la del horizonte.
            vec3 air = physicalSky() ? mix(clearAir(normalize(vec3(rd.x, sea ? 0.06 : 0.10, rd.z))), F.airAmbient.rgb, sea ? 0.30 : 0.45) : horizonColor(rd);
            // La bruma manda hacia delante casi toda la luz que recibe (Henyey-Greenstein): a contraluz, el aire brilla dorado.
            float facing = dot(rd, F.sunTime.xyz), g = 0.80, lobe = (1.0 - g * g) / (12.566 * pow(max(1.0 + g * g - 2.0 * g * facing, 1e-3), 1.5));
            result += T * F.sunColor.rgb * lobe * 0.05 * (1.0 - exp(-(h.t - 15.0) / 900.0));
            result += T * air * skyScale() * haze;
            T *= 1.0 - haze;
        }
        const float c = clamp(-dot(rd, s.n), 0.0, 1.0);
        const vec3 ng = dot(h.n, rd) > 0.0 ? -h.n : h.n; // la normal guardada es la de la malla: la del mapa cambia de un píxel a otro
        const float camDist = length(h.pos - F.camPos.xyz);
        const bool plain = !sea && !s.glass && !s.emitter;
        if (plain || s.emitter) result += T * s.emission;
        if (s.emitter) break;

        // Los rayos que hacen falta: a) el reflejo del vidrio o del agua, o el rebote difuso; b) el reflejo de lo rugoso.
        vec3 dirA = vec3(0), dirB = vec3(0), gotA = vec3(0), gotB = vec3(0);
        bool wantA = false, wantB = false, seeA = true;
        float R = 0.0, motion = 0.0;
        vec4 oldDiffuse = vec4(0), oldRefl = vec4(0);
        bool known = false, skip = false, mirror = false, keepRefl = false;
        vec3 Fr = vec3(0);
        const int beat = ((pix.x >> 3) + (pix.y >> 2) + F.size.w) & 3; // a qué fotograma de cada cuatro le toca a este bloque de 8x4
        const bool turn = (beat & 1) == 0;
        if (sea) {
            dirA = reflect(rd, h.n);
            dirA.y = abs(dirA.y);
            wantA = h.t < 160.0; // de cerca refleja la ciudad y las palmeras; de lejos, sólo el cielo
        } else if (s.glass) { // lámina fina: refleja según el ángulo y deja pasar el resto, teñido
            R = 0.04 + 0.96 * pow(1.0 - c, 5.0);
            dirA = reflect(rd, s.n);
            wantA = maxc(T) * R > 0.003;
        } else {
            mirror = s.rough < kMirrorRoughness;
            Fr = mirror ? fresnel(s.f0, c) : roughFresnel(s.f0, s.rough, c);
            known = first && history(h, ng, camDist, oldDiffuse, oldRefl, motion);
            // Con historia, cada bloque de 8x4 píxeles recalcula la luz difusa un fotograma sí y otro no, y el reflejo en los otros.
            skip = known && oldDiffuse.w >= 8.0 && !turn;
            vec3 t = normalize(cross(abs(s.n.y) < 0.99 ? vec3(0, 1, 0) : vec3(1, 0, 0), s.n)), b = cross(s.n, t);
            if (maxc(s.diffuse) > 0.002 && !skip && first && F.camUp.w > 0.5) {
                float u1 = rand01(seed), phi = 2.0 * PI * rand01(seed), r = sqrt(u1);
                dirA = t * (r * cos(phi)) + b * (r * sin(phi)) + s.n * sqrt(1.0 - u1);
                wantA = true;
                seeA = false;
            }
            // Un brillo ancho y ya promediado apenas cambia: con uno de cada cuatro basta.
            keepRefl = known && oldRefl.w >= 4.0 && (turn || (beat == 3 && s.rough > kWideShine && oldRefl.w >= 10.0 && motion < 0.5));
            if (!mirror && maxc(T * Fr) >= 0.002 && !keepRefl) {
                float u1 = rand01(seed) * 0.98, r = s.rough * s.rough * sqrt(u1 / (1.0 - u1)), phi = 2.0 * PI * rand01(seed);
                dirB = reflect(rd, normalize(s.n + (t * cos(phi) + b * sin(phi)) * r));
                if (dot(dirB, ng) <= 0.0) dirB = reflect(dirB, ng);
                wantB = true;
                // Hojas y briznas no conservan historia (se mueven, tapan y destapan) y su reflejo es un velo ancho y débil: sin rayo, con
                // la luz de alrededor. Si no, cada una arrastra a su bloque entero a trazar los dos rayos en todos los fotogramas.
                if (!known && s.rough > 0.45 && maxc(Fr) < 0.12) {
                    wantB = false;
                    gotB = skyFill(vec3(dirB.x, max(dirB.y, 0.05), dirB.z)) * mix(0.12, 0.55, smoothstep(-0.3, 0.6, dirB.y));
                }
            }
        }
        for (int k = 0; k < 2; ++k) {
            if (!(k == 0 ? wantA : wantB)) continue;
            sharpLook = k == 1 && s.rough < 0.42;
            vec3 got = secondaryLight(s.p, k == 0 ? dirA : dirB, coneWidth + (k == 1 ? 0.2 * s.rough : seeA ? 0.0 : 0.3), k == 0 && seeA, seed);
            sharpLook = false;
            if (k == 0) gotA = got;
            else gotB = got;
        }

        if (sea) {
            vec3 light = water + waterRefl * (wantA ? gotA : seaReflection(dirA, h.slopeVar) * skyScale());
            if (F.sunColor.r > 0.0 && !inShadow(s.p, F.sunTime.xyz, kSunReach)) light += sunGlitter(h, rd);
            result += T * light;
            break;
        }
        if (s.glass) {
            result += T * R * gotA;
            T *= (1.0 - R) * s.f0;
            if (maxc(T) < 0.002) break;
            ro = h.pos + rd * kEps;
            continue;
        }

        sunShared = true; // de aquí al final, todo es desde s.p
        sunKnown = 0;
        // 1. Luz difusa: las farolas y el rebote, acumulados en el tiempo.
        vec3 E = oldDiffuse.rgb;
        float nD = oldDiffuse.w;
        const bool matte = maxc(s.diffuse) > 0.002;
        if (matte && !skip) {
            E = (lampsReach(false) ? directDiffuse(s.p, s.n, seed) : vec3(0)) + (wantA ? gotA : skyFill(s.n) * 0.7);
            nD = known ? min(nD, kDiffuseHistory - 1.0) : 0.0;
            E = mix(oldDiffuse.rgb, E, 1.0 / (nD + 1.0));
            nD += 1.0;
        }
        // Lo acumulado sale promediado y sin detalle: el relieve se lo devuelve la normal, según mire más o menos que su superficie
        // hacia de donde viene la luz de alrededor (el cielo abierto y el lado del sol).
        vec3 from = normalize(vec3(F.sunTime.x * 0.55, 1.0, F.sunTime.z * 0.55) + ng * 0.9);
        float carve = clamp((0.25 + 0.75 * max(dot(s.n, from), 0.0)) / (0.25 + 0.75 * max(dot(ng, from), 0.0)), 0.25, 1.9);
        carve = s.leaf ? 1.0 : clamp(carve * carve, 0.38, 1.7);
        result += T * s.diffuse * E * s.ao * s.ao * carve;
        // El sol y el cielo de fondo, al momento.
        if (matte) {
            vec3 sky = mix(cityAmbient(), vec3(luma(cityAmbient())), kSkyGrey);
            float up = 0.5 + 0.5 * s.n.y, side = dot(s.n, normalize(vec3(F.sunTime.x, 0.15, F.sunTime.z))); // de donde está el sol viene más luz rebotada
            result += T * s.diffuse * s.ao * s.ao * kSkyBounce * (sky * (0.35 + 0.65 * up) + sky * vec3(1.15, 1.0, 0.82) * 0.55 * side);
            result += T * s.diffuse * ((s.sunlit > 0.01 ? sunDiffuse(s.p, s.n, seed) * s.sunlit : vec3(0)) + sunThrough(s, seed));
        }
        if (maxc(s.flake) > 0.001) { // el pigmento, bajo el barniz: un brillo ancho y del color del coche
            Surface under = s;
            under.rough = 0.40;
            vec3 r = reflect(rd, s.n);
            result += T * (1.0 - Fr) * s.flake * (skyFill(vec3(r.x, max(r.y, 0.05), r.z)) * smoothstep(-0.25, 0.35, r.y) * 0.55 + sunHighlight(under, rd, seed) * 0.8 + (cityNight() ? roughHighlights(under, rd, seed) : vec3(0)));
        }
        T *= Fr;

        // 2. Reflejo.
        vec4 newRefl = vec4(0);
        bool stop = maxc(T) < 0.002;
        if (!stop && !mirror) {
            const bool wide = s.rough > kWideShine; // los brillos anchos cambian poco: se acumulan con lo demás
            if (wide && keepRefl) newRefl = oldRefl;
            else {
                vec3 shine = roughHighlights(s, rd, seed) + sunHighlight(s, rd, seed);
                if (!wide) result += T * shine;
                if (keepRefl) newRefl = oldRefl;
                else {
                    float nR = known ? min(oldRefl.w, motion > 0.5 ? 5.0 : kReflectHistory - 1.0) : 0.0;
                    newRefl = vec4(mix(oldRefl.rgb, gotB + (wide ? shine : vec3(0)), 1.0 / (nR + 1.0)), nR + 1.0);
                }
            }
            result += T * newRefl.rgb * mix(1.0, s.ao, 0.7);
            stop = true;
        } else if (!stop) { // el destello del sol (y de noche el de las farolas) en lo pulido
            Surface polished = s;
            polished.rough = 0.085;
            result += T * sunHighlight(polished, rd, seed);
        }
        if (first && F.size.z != 4) curRes[pix.y * F.size.x + pix.x] = Reservoir(newRefl, vec4(ng, camDist), vec4(E, max(nD, 1.0)));
        if (stop || ++bounce >= kInteriorBounces) break;
        sunShared = false;
        ro = s.p;
        rd = reflect(rd, s.n);
        if (dot(rd, ng) <= 0.0) rd = reflect(rd, ng);
    }
    return result;
}
