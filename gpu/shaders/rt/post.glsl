// Exposición, visión nocturna, tonemap fílmico y patrón de supermuestreo.
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// La exposición, distinta de día y de noche como haría una cámara. La curva de color va al final de todo
// (tonemap.glsl).
const float kExposureDay = 0.9, kExposureNight = 1.6, kExposureSunset = 1.9, kExposureInterior = 1.0;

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
