// Cielo: degradado diurno, nubes horneadas (clouds.comp) y cielo nocturno.
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// ---------------------------------------------------------------- cielo
//
// De día: un cielo despejado con los colores de uno real (sacados de fotos, en sRGB y pasados
// a lineal): azul intenso en el cenit que se aclara hacia un horizonte blanco azulado (el aire
// visto de lado es mucho más grueso y dispersa todas las longitudes de onda, no sólo el azul),
// un halo cálido alrededor del sol (dispersión de Mie, la de las partículas grandes, que manda
// la luz hacia delante) y el disco del sol. Se probó el modelo analítico de Preetham, pero con
// este tonemap salía grisáceo y con el horizonte violeta.
vec3 srgbToLinear(vec3 c) { return pow(c, vec3(2.2)); }
bool hideSun = false; // no pintar el disco del sol
// Al atardecer la luz del sol cruza cientos de kilómetros de aire, que se queda con el azul: del lado
// del sol el horizonte es naranja; del contrario, rosa (la luz rojiza que vuelve) sobre la franja
// azulada de la sombra de la Tierra; arriba sigue siendo azul, más oscuro.
vec3 sunsetSky(vec3 rd, vec3 sunDir) {
    float up = max(rd.y, 0.0);
    float side = dot(normalize(rd.xz + 1e-6), normalize(sunDir.xz)) * 0.5 + 0.5; // 1 = hacia el sol
    vec3 low = mix(vec3(0.34, 0.115, 0.095), vec3(0.80, 0.215, 0.026), side * side * side);
    vec3 mid = mix(vec3(0.115, 0.070, 0.175), vec3(0.38, 0.115, 0.050), side * side);
    const vec3 high = vec3(0.026, 0.050, 0.190), zenith = vec3(0.012, 0.030, 0.130);
    vec3 col = mix(low, mid, smoothstep(0.0, 0.20, up));
    col = mix(col, high, smoothstep(0.08, 0.38, up));
    col = mix(col, zenith, smoothstep(0.40, 1.0, up));
    float cosGamma = max(dot(rd, sunDir), 0.0);
    col += vec3(1.0, 0.50, 0.16) * (0.07 * pow(cosGamma, 14.0) + 0.55 * pow(cosGamma, 200.0));
    if (!hideSun) col += vec3(1.0, 0.62, 0.26) * (smoothstep(0.99986, 0.99992, cosGamma) * 45.0);
    return rd.y < 0.0 ? col * mix(1.0, 0.5, clamp(-rd.y * 4.0, 0.0, 1.0)) : col;
}

vec3 daySky(vec3 rd, vec3 sunDir) {
    if (F.prevRight.w > 0.5) return sunsetSky(rd, sunDir);
    // Un cielo despejado de verano: azul profundo en el cenit y muy pálido en el horizonte.
    const vec3 zenith = vec3(0.013, 0.075, 0.33);   // sRGB ~ (31, 77, 156): azul profundo
    const vec3 mid = vec3(0.050, 0.19, 0.52);        // sRGB ~ (63, 120, 191), a media altura
    const vec3 horizon = vec3(0.38, 0.57, 0.83);    // sRGB ~ (166, 198, 234)
    float up = rd.y;
    vec3 col = up >= 0.0 ? (up < 0.25 ? mix(horizon, mid, pow(up / 0.25, 0.7)) : mix(mid, zenith, pow((up - 0.25) / 0.75, 0.8)))
                         : horizon * mix(1.0, 0.6, clamp(-up * 4.0, 0.0, 1.0)); // bajo el horizonte, algo más oscuro
    float cosGamma = max(dot(rd, sunDir), 0.0);
    col += vec3(1.0, 0.88, 0.70) * (0.12 * pow(cosGamma, 6.0) + 0.5 * pow(cosGamma, 120.0)); // halo
    if (!hideSun) col += vec3(1.0, 0.95, 0.85) * (smoothstep(0.99955, 0.9998, cosGamma) * 30.0);         // disco
    return col;
}

vec4 readClouds(sampler2D tex, vec2 uv) {
    // 4 muestras a medio texel: el patrón de 2x2 con que se hornea (ver clouds.comp) se cancela.
    vec2 h = 0.5 / vec2(textureSize(tex, 0));
    return 0.25 * (textureLod(tex, uv + h, 0.0) + textureLod(tex, uv + vec2(-h.x, h.y), 0.0) +
                   textureLod(tex, uv + vec2(h.x, -h.y), 0.0) + textureLod(tex, uv - h, 0.0));
}

// Como cloudCoord, pero con la distancia de verdad de la nube que se ve en esa dirección: una torre a
// 25 km y una nubecita a 5 km no se desplazan lo mismo con el viento (si se supone la misma altura
// para todas, las torres se ven dobles durante el fundido).
vec2 cloudCoordAt(vec3 rd, float age, sampler2D dist) {
    vec2 uv = skyEncode(rd);
    for (int i = 0; i < 2; ++i) uv = skyEncode(rd * textureLod(dist, uv, 0.0).r + kWind * age);
    return uv;
}

// Nubes: leídas de las texturas horneadas (la actual y la anterior, fundidas).
vec4 cloudLayer(vec3 rd) {
    if (rd.y <= 0.0) return vec4(0.0, 0.0, 0.0, 1.0);
    return mix(readClouds(skyBefore, cloudCoordAt(rd, F.skyInfo.w, distBefore)),
               readClouds(skyNow, cloudCoordAt(rd, F.skyInfo.z, distNow)), F.skyInfo.x);
}

// El cielo sin nubes (para reflejos débiles en vidrios, donde no se distinguirían).
vec3 skyColorClear(vec3 rd) {
    float night = F.sunColor.w;
    vec3 day = daySky(rd, F.sunTime.xyz);
    return night <= 0.0 ? day : mix(day, vec3(0.010, 0.014, 0.025), night);
}

// El cielo justo en el horizonte en la dirección de rd, sin nubes: el color de la bruma.
vec3 horizonColor(vec3 rd) {
    vec3 d = normalize(vec3(rd.x, 0.0, rd.z) + vec3(1e-6, 0.0, 0.0));
    if (F.sunColor.w <= 0.0) return daySky(d, F.sunTime.xyz);
    return vec3(0.018, 0.026, 0.045) + vec3(0.15, 0.18, 0.25) * pow(max(dot(d, F.sunTime.xyz), 0.0), 60.0) * 0.3;
}

// Cielo de día o de noche (estrellas y luna), con nubes. De noche, F.sunTime.xyz es la
// dirección de la luna.
vec3 skyColor(vec3 rd) {
    float night = F.sunColor.w;
    vec4 cl = cloudLayer(rd); // rgb = luz de las nubes, a = cuánto cielo de detrás se ve
    if (night <= 0.0) return daySky(rd, F.sunTime.xyz) * cl.a + cl.rgb;
    // Noche: azul marino casi negro arriba y un poco más claro en el horizonte.
    vec3 n = mix(vec3(0.018, 0.026, 0.045), vec3(0.002, 0.004, 0.012), clamp(sqrt(max(rd.y, 0.0)), 0.0, 1.0));
    if (rd.y > 0.0) { // estrellas: puntos aleatorios en una rejilla de direcciones
        vec3 q = rd * 350.0;
        float hs = hash3(ivec3(floor(q)));
        if (hs > 0.9985) {
            float sz = max(0.0, 1.0 - length(fract(q) - 0.5) * 2.5);
            n += vec3(0.9, 0.95, 1.0) * sz * ((hs - 0.9985) / 0.0015) * 1.5 * smoothstep(0.0, 0.15, rd.y);
        }
    }
    float m = dot(rd, F.sunTime.xyz); // luna: disco y halo
    n += vec3(0.85, 0.88, 0.95) * smoothstep(0.99955, 0.9997, m) * 2.0 +
         vec3(0.15, 0.18, 0.25) * pow(max(m, 0.0), 60.0) * 0.3;
    return n * cl.a + cl.rgb; // las nubes tapan las estrellas
}

// El cielo que refleja el mar lejano hacia la dirección r (sea_sky.comp), con las olas más finas que el
// píxel: por término medio inclinan el reflejo hacia arriba.
vec3 seaReflection(vec3 r, vec2 variance) {
    vec3 d = normalize(vec3(r.x, abs(r.y) + 1.1 * sqrt(variance.x + variance.y), r.z));
    vec4 cl = textureLod(seaSky, vec2(atan(d.z, d.x) * (1.0 / 6.2831853), sqrt(d.y)), 0.0);
    return skyColorClear(d) * cl.a + cl.rgb;
}
