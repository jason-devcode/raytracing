// El mar: olas grandes (las 5 de common.glsl, que son geometría) y encima el oleaje fino de
// ocean_waves.comp, que inclina la normal; color y el brillo del sol.
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

const float kOceanSize[4] = float[4](311.0, 61.0, 17.0, 4.7); // el lado de cada baldosa (ocean_waves.comp)

// Fresnel del agua con olas más finas que el píxel: de refilón, un mar rizado refleja bastante menos que
// un espejo, porque las caras que se ven son las que miran hacia aquí (ajuste de Bruneton, 2010).
float seaFresnel(float cosI, float variance) {
    float s = sqrt(variance);
    return 0.02 + 0.98 * pow(1.0 - cosI, 5.0 * exp(-2.69 * s)) / (1.0 + 22.7 * s * sqrt(s));
}

void shadeWater(inout Hit h, vec3 rd, float coneWidth) {
    float time = F.sunTime.w, amp = F.p1.x;
    // La huella del píxel sobre el agua: estrecha de lado y alargada en la dirección en que se mira.
    vec2 f = normalize(rd.xz + vec2(1e-6, 0.0));
    vec2 across = vec2(-f.y, f.x) * coneWidth, along = f * coneWidth / max(-rd.y, 0.02);
    // Rachas: zonas más rizadas y otras más lisas, como las marca el viento. También disimulan que las
    // baldosas se repiten.
    float gust = mix(0.70, 1.22, smoothstep(0.25, 0.75, 0.6 * valueNoise(vec3(h.pos.xz / 130.0, 0.03 * time)) +
                                                        0.4 * valueNoise(vec3(h.pos.xz / 37.0, 0.05 * time))));
    gust = mix(gust, 1.0, smoothstep(250.0, 1500.0, h.t));
    // Y el sitio donde se leen se deforma poco a poco (decenas de metros cada 400), para que las
    // repeticiones no caigan alineadas en una cuadrícula.
    vec2 q = h.pos.xz + 45.0 * vec2(valueNoise(vec3(h.pos.xz / 410.0, 7.5)), valueNoise(vec3(h.pos.xz / 410.0, 19.5)));
    // Las 5 olas grandes son senos perfectos: de cerca mueven los objetos y no se nota, pero de lejos
    // forman un rayado. Donde dejan de ser geometría (45 m) las sustituye la capa de 311 m.
    float swell = smoothstep(18.0, 60.0, h.t);
    vec2 slope = vec2(0.0), var = vec2(0.0);
    float high = 0.0;
    for (int c = 0; c < 4; ++c) {
        float s = 1.0 / kOceanSize[c], w = c == 0 ? swell : 1.0;
        if (w <= 0.0) continue;
        vec4 t = textureGrad(oceanSlopes, vec3(q * s, c), across * s, along * s);
        slope += w * t.xy;
        var += w * max(t.zw - t.xy * t.xy, 0.0);
        if (c > 0) high += textureGrad(oceanHeights, vec3(q * s, c), across * s, along * s).x;
    }
    slope *= gust * amp;
    var *= gust * gust * amp * amp;
    vec3 big = oceanNormal(h.pos.xz, time, amp, coneWidth / max(-rd.y, 0.05));
    slope += -big.xz / big.y * (0.8 * (1.0 - swell));
    h.slopeVar = var + 6e-4; // siempre queda algún rizo
    h.n = normalize(vec3(-slope.x, 1.0, -slope.y));
    // Una cara que mira hacia el otro lado no se vería: la taparía la ola de delante.
    float back = dot(h.n, rd);
    if (back > -0.02) h.n = normalize(h.n - rd * (back + 0.02));
    h.refl = seaFresnel(clamp(-dot(rd, h.n), 0.0, 1.0), 0.5 * (h.slopeVar.x + h.slopeVar.y));

    // El color del agua: azul marino casi negro (el mar profundo devuelve muy poca luz, y casi sólo azul),
    // y más verde y claro donde la luz atraviesa el agua fina de una cresta. Viene de dentro, de un volumen
    // de metros: la sombra de una esfera apenas la cambia. Por eso va como luz propia, sin rayo de sombra.
    float crest = clamp((oceanHeight(h.pos.xz, time, amp) * (1.0 - swell) + high) / (kWaveAmp * amp) * 0.5 + 0.35, 0.0, 1.0);
    float through = crest * crest * clamp(1.0 + dot(rd, F.sunTime.xyz), 0.3, 1.6);
    vec3 body = vec3(0.0022, 0.0125, 0.0300) + vec3(0.0025, 0.0240, 0.0290) * through;
    h.albedo = vec3(0.0);
    h.emission = body * (F.sunColor.rgb + (physicalSky() ? 1.9 * F.airAmbient.rgb : vec3(0.35)));
    h.emission *= mix(1.0, 0.45, F.sunColor.w);

    // Sin espuma: con olas de 30 cm un mar de verdad no rompe.
}

// El sol (o la luna) reflejado en las olas más finas que el píxel: qué parte de ellas está justo
// inclinada para mandar su luz hacia aquí (Cox y Munk, 1954). Donde caben muchas olas en un píxel es un
// resplandor; de cerca, destellos sueltos.
vec3 sunGlitter(Hit h, vec3 rd) {
    vec3 L = F.sunTime.xyz, m = normalize(L - rd);
    if (m.y <= 0.05) return vec3(0.0);
    vec2 d = -m.xz / m.y + h.n.xz / h.n.y, v = h.slopeVar;
    float p = exp(-0.5 * (d.x * d.x / v.x + d.y * d.y / v.y)) / (6.2831853 * sqrt(v.x * v.y));
    float fr = 0.02 + 0.98 * pow(1.0 - clamp(dot(m, L), 0.0, 1.0), 5.0);
    float m2 = m.y * m.y;
    return F.sunColor.rgb * min(3.14159265 * fr * p / (4.0 * m2 * m2 * max(-rd.y, 0.13)), 9.0);
}
