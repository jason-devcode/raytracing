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
vec3 daySky(vec3 rd, vec3 sunDir) {
    // Un cielo despejado de verano: azul profundo en el cenit y muy pálido en el horizonte.
    const vec3 zenith = vec3(0.004, 0.045, 0.40);   // sRGB ~ (14, 60, 170): azul profundo
    const vec3 mid = vec3(0.025, 0.17, 0.62);       // sRGB ~ (45, 115, 207), a media altura
    const vec3 horizon = vec3(0.38, 0.57, 0.83);    // sRGB ~ (166, 198, 234)
    float up = rd.y;
    vec3 col = up >= 0.0 ? (up < 0.25 ? mix(horizon, mid, pow(up / 0.25, 0.7)) : mix(mid, zenith, pow((up - 0.25) / 0.75, 0.8)))
                         : horizon * mix(1.0, 0.6, clamp(-up * 4.0, 0.0, 1.0)); // bajo el horizonte, algo más oscuro
    float cosGamma = max(dot(rd, sunDir), 0.0);
    col += vec3(1.0, 0.88, 0.70) * (0.12 * pow(cosGamma, 6.0) + 0.5 * pow(cosGamma, 120.0)); // halo
    col += vec3(1.0, 0.95, 0.85) * (smoothstep(0.99955, 0.9998, cosGamma) * 30.0);         // disco
    return col;
}

// Nubes: leídas de la textura horneada. u = acimut, v = raíz del seno de la altura (más
// resolución cerca del horizonte), igual que texelDir() en clouds.comp.
vec4 cloudLayer(vec3 rd) {
    if (rd.y <= 0.0) return vec4(0.0, 0.0, 0.0, 1.0);
    vec2 uv = vec2(atan(rd.z, rd.x) * (1.0 / 6.2831853), sqrt(rd.y));
    // 4 muestras a medio texel alrededor (un desenfoque mínimo): el horneado desplaza cada texel
    // un poco al azar para que no se vean bandas, y en los bordes muy brillantes eso se notaba
    // como grano.
    vec2 h = 0.5 / vec2(textureSize(skyNow, 0));
    vec4 now = 0.25 * (textureLod(skyNow, uv + vec2(h.x, h.y), 0.0) + textureLod(skyNow, uv + vec2(-h.x, h.y), 0.0) +
                       textureLod(skyNow, uv + vec2(h.x, -h.y), 0.0) + textureLod(skyNow, uv - h, 0.0));
    vec4 before = 0.25 * (textureLod(skyBefore, uv + vec2(h.x, h.y), 0.0) + textureLod(skyBefore, uv + vec2(-h.x, h.y), 0.0) +
                          textureLod(skyBefore, uv + vec2(h.x, -h.y), 0.0) + textureLod(skyBefore, uv - h, 0.0));
    return mix(before, now, F.skyInfo.x);
}

// El cielo sin nubes (para reflejos débiles en vidrios, donde no se distinguirían).
vec3 skyColorClear(vec3 rd) {
    float night = F.sunColor.w;
    vec3 day = daySky(rd, F.sunTime.xyz);
    return night <= 0.0 ? day : mix(day, vec3(0.010, 0.014, 0.025), night);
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
