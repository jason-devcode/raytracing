// Exposición, visión nocturna, tonemap fílmico y patrón de supermuestreo.
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// Tonemap fílmico (la curva ACES, en la aproximación de Krzysztof Narkowicz): pasa la luz
// (de 0 a infinito) a [0, 1] con una curva en S como la de la película: sombras con algo de
// contraste, medios tonos con su saturación y altas luces que se acercan al blanco poco a poco.
// El Reinhard de antes (x / (1 + x)) aplastaba las altas luces y lo desaturaba todo hacia un
// pastel lavado. La exposición es distinta de día y de noche, como haría una cámara.
const float kExposureDay = 0.9, kExposureNight = 1.6, kExposureInterior = 1.0;

// Visión nocturna (efecto Purkinje): con poca luz el ojo pierde los colores y lo ve todo algo
// azulado. De noche, lo que está poco iluminado se desatura hacia un gris azulado; lo que está
// bien iluminado (bajo una lámpara) conserva su color. Sin esto, el prado a la luz de la luna se
// veía verde chillón.
vec3 nightVision(vec3 c) {
    float night = F.sunColor.w;
    if (night <= 0.0) return c;
    float lum = dot(c, vec3(0.2126, 0.7152, 0.0722));
    float dim = night * (1.0 - smoothstep(0.01, 0.12, lum)) * 0.6;
    return mix(c, lum * vec3(0.75, 0.9, 1.25), dim);
}
// La parte de un color que se derrama en un halo: sólo lo que brilla de verdad (luces, el sol y sus
// reflejos), no una pared blanca al sol.
vec3 glowPart(vec3 x) {
    float lum = dot(x, vec3(0.2126, 0.7152, 0.0722));
    return min(x, vec3(60.0)) * smoothstep(2.5, 6.0, lum);
}
vec3 filmic(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

