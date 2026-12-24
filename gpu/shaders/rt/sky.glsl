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
    const vec3 zenith = vec3(0.013, 0.075, 0.33);   // sRGB ~ (31, 77, 156): azul profundo
    const vec3 mid = vec3(0.050, 0.19, 0.52);        // sRGB ~ (63, 120, 191), a media altura
    const vec3 horizon = vec3(0.38, 0.57, 0.83);    // sRGB ~ (166, 198, 234)
    float up = rd.y;
    vec3 col = up >= 0.0 ? (up < 0.25 ? mix(horizon, mid, pow(up / 0.25, 0.7)) : mix(mid, zenith, pow((up - 0.25) / 0.75, 0.8)))
                         : horizon * mix(1.0, 0.6, clamp(-up * 4.0, 0.0, 1.0)); // bajo el horizonte, algo más oscuro
    float cosGamma = max(dot(rd, sunDir), 0.0);
    col += vec3(1.0, 0.88, 0.70) * (0.12 * pow(cosGamma, 6.0) + 0.5 * pow(cosGamma, 120.0)); // halo
    col += vec3(1.0, 0.95, 0.85) * (smoothstep(0.99955, 0.9998, cosGamma) * 30.0);         // disco
    return col;
}

// Dónde está ahora en la textura lo que se ve en la dirección rd, si se horneó hace age segundos
// (o para dentro de -age): el viento ha movido las nubes. Se busca el punto del rayo a la altura
// típica de las bases, que es lo que se ve desde abajo, y se deshace lo que ha avanzado. Así las
// nubes se mueven en cada fotograma, y las dos texturas que se funden coinciden aunque se
// hornearan con medio minuto de diferencia (si no, se verían dobles).
vec2 cloudCoord(vec3 rd, float age) {
    const float H = 1700.0;
    float t = 2.0 * H / (rd.y + sqrt(rd.y * rd.y + 2.0 * H / kEarthRadius)); // con la curvatura de la Tierra
    return skyEncode(rd * t + kWind * age);
}
vec4 readClouds(sampler2D tex, vec2 uv) {
    // 4 muestras a medio texel: el patrón de 2x2 con que se hornea (ver clouds.comp) se cancela.
    vec2 h = 0.5 / vec2(textureSize(tex, 0));
    return 0.25 * (textureLod(tex, uv + h, 0.0) + textureLod(tex, uv + vec2(-h.x, h.y), 0.0) +
                   textureLod(tex, uv + vec2(h.x, -h.y), 0.0) + textureLod(tex, uv - h, 0.0));
}

// Nubes: leídas de las texturas horneadas (la actual y la anterior, fundidas).
vec4 cloudLayer(vec3 rd) {
    if (rd.y <= 0.0) return vec4(0.0, 0.0, 0.0, 1.0);
    return mix(readClouds(skyBefore, cloudCoord(rd, F.skyInfo.w)), readClouds(skyNow, cloudCoord(rd, F.skyInfo.z)),
               F.skyInfo.x);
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

// Lo que refleja por término medio el mar lejano en la dirección rd: allí en cada píxel caben miles
// de olas, cada una mirando a un sitio, así que se promedia una zona amplia de cielo. (Con un solo
// rayo por píxel salía moteado de blanco y azul.)
vec3 seaReflection(vec3 rd) {
    vec3 sum = vec3(0.0);
    vec2 f = normalize(rd.xz + vec2(1e-6, 0.0)), s = vec2(-f.y, f.x);
    // 12 direcciones en una rejilla de 4x3, movidas dentro de su casilla de un píxel a otro y de un
    // fotograma a otro (con unas fijas salían franjas verticales).
    vec2 px = vec2(gl_GlobalInvocationID.xy);
    float n = fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715))));
    vec2 jit = fract(vec2(n, n * 7.13) + float(F.size.w & 63) * vec2(0.7548776662, 0.5698402910));
    for (int i = 0; i < 12; ++i) {
        float side = 0.9 * ((float(i & 3) + jit.x) / 4.0 - 0.5), v = (float(i >> 2) + jit.y) / 3.0;
        float up = 0.08 + 0.75 * v * v;
        vec2 h = f + s * side;
        vec3 d = normalize(vec3(h.x, up, h.y));
        vec4 cl = mix(textureLod(skyBefore, cloudCoord(d, F.skyInfo.w), 0.0),
                      textureLod(skyNow, cloudCoord(d, F.skyInfo.z), 0.0), F.skyInfo.x);
        sum += skyColorClear(d) * cl.a + cl.rgb;
    }
    return sum / 12.0;
}
