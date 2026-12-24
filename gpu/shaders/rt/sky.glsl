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

// El sol. Su disco mide medio grado, bastante menos de lo que uno recuerda; lo que lo hace parecer grande es
// el resplandor, que nace en el propio ojo (o en la lente) y cae muy deprisa. El borde es más oscuro y rojizo
// que el centro, y cerca del horizonte el aire lo achata.
vec3 sunDisc(vec3 rd, vec3 sunDir, vec3 color) {
    float c = dot(rd, sunDir);
    if (c < 0.9) return vec3(0.0);
    vec3 t = normalize(vec3(-sunDir.z, 0.0, sunDir.x)), b = cross(t, sunDir);
    float squash = mix(0.80, 1.0, smoothstep(0.0, 0.10, sunDir.y));
    vec2 q = vec2(dot(rd, t), dot(rd, b) / squash);
    const float kRadius = 0.0050;
    float r = length(q) / kRadius, soft = max(F.p0.z / kRadius, 0.02);
    float mu = sqrt(max(1.0 - r * r, 0.0));
    vec3 limb = 1.0 - vec3(0.45, 0.60, 0.75) * (1.0 - mu);
    // Al ponerse, cien veces más débil: se le puede mirar, y se ve su color.
    vec3 disc = mix(32.0, 260.0, smoothstep(0.02, 0.30, sunDir.y)) * limb * (1.0 - smoothstep(1.0 - soft, 1.0 + soft, r));
    float a = length(q);
    float glare = 2.6 * exp(-a / 0.0065) + 0.45 * exp(-a / 0.022) + 0.075 * exp(-a / 0.075);
    return color * (disc + glare * mix(0.45, 1.0, smoothstep(0.0, 0.2, sunDir.y)));
}

// ---------------------------------------------------------------- el cielo de cualquier hora (atmosphere.h)

bool physicalSky() { return F.airSun.w > 0.5; }

// El azul de la noche: el poco brillo que tiene el cielo sin sol.
vec3 nightAir(float up) { return mix(vec3(0.018, 0.026, 0.045), vec3(0.003, 0.005, 0.014), clamp(sqrt(max(up, 0.0)), 0.0, 1.0)); }

// Sin nubes, ni sol, ni estrellas.
vec3 clearAir(vec3 rd) {
    vec3 S = F.airSun.xyz;
    float up = max(rd.y, 0.0);
    float u = acos(clamp(dot(normalize(rd.xz + vec2(1e-6)), normalize(S.xz + vec2(1e-6))), -1.0, 1.0)) / 3.14159265;
    float v = sqrt(asin(min(up, 1.0)) / 1.5707963);
    vec2 size = vec2(textureSize(airTable, 0));
    vec3 col = textureLod(airTable, (vec2(u, v) * (size - 1.0) + 0.5) / size, 0.0).rgb;
    float night = F.sunColor.w;
    if (night > 0.0) {
        float m = max(dot(rd, F.airMoon.xyz), 0.0) * smoothstep(-0.05, 0.05, F.airMoon.y);
        col += night * (nightAir(up) + vec3(0.15, 0.18, 0.25) * (0.030 * pow(m, 12.0) + 0.13 * pow(m, 400.0)));
    }
    return rd.y < 0.0 ? col * mix(1.0, 0.55, clamp(-rd.y * 4.0, 0.0, 1.0)) : col;
}

// Las estrellas, girando alrededor de la polar. Pocas brillantes y muchas débiles, cada una con el color de su
// temperatura, y la Vía Láctea: una banda de luz difusa con nubes de polvo.
vec3 stars(vec3 rd) {
    const vec3 pole = vec3(-0.170, 0.643, -0.747);
    float a = F.airMoon.w, c = cos(a), s = sin(a);
    vec3 d = rd * c + cross(pole, rd) * s + pole * dot(pole, rd) * (1.0 - c);
    vec3 sum = vec3(0.0);
    for (int k = 0; k < 2; ++k) {
        vec3 q = d * (k == 0 ? 190.0 : 420.0) + float(k) * 17.0;
        ivec3 cell = ivec3(floor(q));
        float h = hash3(cell);
        float rare = k == 0 ? 0.9965 : 0.9945;
        if (h < rare) continue;
        float mag = (h - rare) / (1.0 - rare), tone = hash3(cell + 31);
        // Nunca más finas que un píxel: si no, unos fotogramas se ven y otros no.
        float size = min(max(k == 0 ? 0.16 : 0.22, 1.1 * F.p0.z * (k == 0 ? 190.0 : 420.0)), 0.5);
        float dotShape = max(0.0, 1.0 - length(fract(q) - 0.5) / size);
        vec3 tint = mix(vec3(1.0, 0.78, 0.58), vec3(0.72, 0.82, 1.0), smoothstep(0.1, 0.8, tone));
        sum += tint * dotShape * dotShape * (k == 0 ? 0.9 + 9.0 * pow(mag, 5.0) : 0.28 + 0.9 * mag * mag);
    }
    const vec3 galaxy = normalize(vec3(0.62, 0.35, 0.70));
    float band = dot(d, galaxy), wide = exp(-band * band / 0.030);
    float dust = fbm(d * 5.0 + 3.0, 0.0), lane = smoothstep(0.42, 0.62, fbm(d * 9.0, 0.0)) * exp(-band * band / 0.006);
    sum += vec3(0.017, 0.0175, 0.021) * wide * (0.15 + 1.7 * dust * dust) * (1.0 - 0.75 * lane);
    return sum * smoothstep(0.0, 0.22, rd.y); // cerca del horizonte el aire se las come
}

// La luna, algo mayor que la de verdad. Es una bola iluminada por el sol: la fase sale sola.
vec3 moonDisc(vec3 rd, out float cover) {
    vec3 M = F.airMoon.xyz;
    cover = 0.0;
    if (dot(rd, M) < 0.999 || M.y < -0.02) return vec3(0.0);
    vec3 t = normalize(vec3(-M.z, 0.0, M.x)), b = cross(t, M);
    const float kRadius = 0.0075;
    vec2 q = vec2(dot(rd, t), dot(rd, b)) / kRadius;
    float r = length(q), soft = max(F.p0.z / kRadius, 0.02);
    cover = 1.0 - smoothstep(1.0 - soft, 1.0 + soft, r);
    if (cover <= 0.0) return vec3(0.0);
    vec3 n = normalize(t * q.x + b * q.y - M * sqrt(max(1.0 - r * r, 0.0)));
    float lit = smoothstep(-0.02, 0.35, dot(n, F.airSun.xyz));
    vec3 local = vec3(q, sqrt(max(1.0 - r * r, 0.0)));
    float seas = smoothstep(0.40, 0.62, fbm(local * 1.7 + 4.0, 0.0)), craters = fbm(local * 8.0, 0.0);
    vec3 ground = mix(vec3(1.0, 0.97, 0.90), vec3(0.40, 0.40, 0.42), seas) * (0.78 + 0.45 * craters);
    // De día se ve pálida, con el azul del aire por delante.
    return ground * (lit * mix(0.45, 0.50, F.sunColor.w) + 0.012 * F.sunColor.w);
}

vec3 airWithClouds(vec3 rd, vec4 cl) {
    vec3 col = clearAir(rd);
    if (rd.y >= 0.0) {
        float cover;
        vec3 moon = moonDisc(rd, cover);
        if (F.sunColor.w > 0.0) col += stars(rd) * F.sunColor.w * F.sunColor.w * (1.0 - cover);
        col += moon;
        if (!hideSun && F.airSun.y > -0.03) col += sunDisc(rd, F.airSun.xyz, F.airSunColor.rgb) * smoothstep(-0.0060, 0.0, rd.y);
    }
    return col * cl.a + cl.rgb;
}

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
    if (!hideSun) col += sunDisc(rd, sunDir, vec3(1.0, 0.60, 0.24));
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
    if (!hideSun) col += sunDisc(rd, sunDir, vec3(1.0, 0.95, 0.85));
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
    return mix(readClouds(skyBefore, cloudCoordAt(rd, F.skyInfo.w, distBefore)) * vec4(F.cloudBefore.rgb, 1.0),
               readClouds(skyNow, cloudCoordAt(rd, F.skyInfo.z, distNow)) * vec4(F.cloudNow.rgb, 1.0), F.skyInfo.x);
}

// El cielo sin nubes (para reflejos débiles en vidrios, donde no se distinguirían).
vec3 skyColorClear(vec3 rd) {
    if (physicalSky()) return clearAir(rd);
    float night = F.sunColor.w;
    vec3 day = daySky(rd, F.sunTime.xyz);
    return night <= 0.0 ? day : mix(day, vec3(0.010, 0.014, 0.025), night);
}

// El cielo justo en el horizonte en la dirección de rd, sin nubes: el color de la bruma.
vec3 horizonColor(vec3 rd) {
    vec3 d = normalize(vec3(rd.x, 0.0, rd.z) + vec3(1e-6, 0.0, 0.0));
    if (physicalSky()) return clearAir(normalize(d + vec3(0.0, 0.012, 0.0)));
    if (F.sunColor.w <= 0.0) return daySky(d, F.sunTime.xyz);
    return vec3(0.018, 0.026, 0.045) + vec3(0.15, 0.18, 0.25) * pow(max(dot(d, F.sunTime.xyz), 0.0), 60.0) * 0.3;
}

// Cielo de día o de noche (estrellas y luna), con nubes. De noche, F.sunTime.xyz es la
// dirección de la luna.
vec3 skyColor(vec3 rd) {
    float night = F.sunColor.w;
    vec4 cl = cloudLayer(rd); // rgb = luz de las nubes, a = cuánto cielo de detrás se ve
    if (physicalSky()) return airWithClouds(rd, cl);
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
    return skyColorClear(d) * cl.a + cl.rgb * mix(F.cloudBefore.rgb, F.cloudNow.rgb, F.skyInfo.x);
}
