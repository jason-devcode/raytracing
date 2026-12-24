// Óptica física: Fresnel dieléctrico, película fina (burbujas), cuarzo.
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// ---------------------------------------------------------------- óptica: cristal y burbujas
//
// Cuarzo: índice de refracción 1.54. Absorción (Beer-Lambert): la luz que atraviesa d unidades
// de cristal se queda en exp(-σ·d) por canal; σ absorbe sobre todo el rojo, así que el color
// aguamarina sale del grosor que recorre (intenso donde es grueso, casi transparente en los
// bordes finos), no de un tinte fijo.
const float kCrystalIor = 1.54;
const vec3 kCrystalAbsorb = vec3(1.4, 0.22, 0.10);

// Fresnel exacto de un dieléctrico (promedio de las polarizaciones s y p).
float fresnelDielectric(float cosI, float cosT, float eta) {
    float rs = (eta * cosI - cosT) / (eta * cosI + cosT);
    float rp = (cosI - eta * cosT) / (cosI + eta * cosT);
    return 0.5 * (rs * rs + rp * rp);
}

// Película fina (una pompa de jabón: agua de índice 1.33 de unos cientos de nanómetros entre
// aire y aire). La luz se refleja en las dos caras, y las dos ondas se suman o se anulan según
// la diferencia de camino, que depende del grosor, del ángulo y de la longitud de onda: por eso
// cada color se refleja con distinta intensidad (fórmula de Airy, por canal a 650, 532 y 450 nm).
// Con grosor 0 no refleja nada (la "película negra" de una pompa a punto de romperse).
vec3 thinFilmReflectance(float cosI, float thicknessNm) {
    const float n = 1.33;
    float sinT2 = (1.0 - cosI * cosI) / (n * n);
    float cosT = sqrt(max(1.0 - sinT2, 0.0));
    float r1 = fresnelDielectric(cosI, cosT, 1.0 / n);            // reflectancia de una cara
    float Fc = 4.0 * r1 / max((1.0 - r1) * (1.0 - r1), 1e-6);    // coeficiente de finura
    vec3 delta = 4.0 * 3.14159265 * n * thicknessNm * cosT / vec3(650.0, 532.0, 450.0);
    vec3 s2 = sin(0.5 * delta);
    s2 *= s2;
    return Fc * s2 / (1.0 + Fc * s2);
}

// Grosor de la película en un punto de la burbuja (p: en la esfera unidad): más fina arriba,
// porque el agua escurre hacia abajo, y con remolinos que se mueven.
float bubbleThickness(vec3 p, uint seed) {
    float t = F.sunTime.w * 0.15;
    float swirl = valueNoise(p * 2.2 + vec3(float(seed & 255u), t, -t)) - 0.5;
    return max(80.0, 450.0 - 320.0 * p.y + 260.0 * swirl);
}

// Fuego: un volumen que emite luz, dentro de una esfera de centro c y radio r. La forma es un cono que
// se afila hacia arriba, deformado por un ruido que sube con el aire caliente: abajo apenas se mueve y
// arriba se deshace en lenguas. Se suma la luz a lo largo del rayo; más caliente (amarilla) en el
// centro y roja en el borde.
vec3 flame(vec3 from, vec3 rd, float L, vec3 c, float r, ivec2 pix) {
    const int kSteps = 20;
    float ds = L / float(kSteps), time = F.sunTime.w;
    vec3 sum = vec3(0);
    float start = fract(52.9829189 * fract(dot(vec2(pix) + 5.588238 * float(F.size.w & 15), vec2(0.06711056, 0.00583715))));
    for (int i = 0; i < kSteps; ++i) {
        vec3 q = (from + rd * ((float(i) + start) * ds) - c) / r;
        float y = 0.5 * (q.y + 1.0); // 0 abajo, 1 arriba
        // El ruido, estirado a lo alto, sube deprisa; el fino, más deprisa todavía.
        vec3 s = vec3(q.x * 3.6, q.y * 1.5 - 2.3 * time, q.z * 3.6);
        float n = valueNoise(s) - 0.5, m = valueNoise(s * vec3(2.4, 2.0, 2.4) + vec3(3.0, -1.7 * time, 7.0)) - 0.5,
              k = valueNoise(s * vec3(5.1, 4.0, 5.1) + vec3(9.0, -3.5 * time, 1.0)) - 0.5;
        vec2 a = q.xz + vec2(n, m) * (0.75 * y);
        // Varias lenguas: el borde sube o baja según el ruido, y se rompe hacia la punta.
        float body = 0.58 * pow(max(1.0 - y * (1.0 + 0.9 * n), 0.0), 1.15);
        float d = body + (0.50 * n + 0.45 * m + 0.35 * k) * (0.15 + 1.1 * y) - 0.16 * y - length(a);
        float heat = clamp(d / 0.30, 0.0, 1.0) * smoothstep(0.02, 0.14, y) * (1.0 - smoothstep(0.75, 1.0, length(q)));
        sum += mix(vec3(1.0, 0.15, 0.015), vec3(1.0, 0.50, 0.12), heat * heat) * heat * ds;
    }
    return sum * (5.0 / r);
}
