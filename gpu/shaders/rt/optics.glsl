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
