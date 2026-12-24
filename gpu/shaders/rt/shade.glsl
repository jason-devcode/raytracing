// Bruma y sombreado de un solo impacto (shadeOnce), para reflejos secundarios.
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// Color de la bruma: el del cielo en el horizonte en esa dirección. Lo lejano se funde con el
// horizonte, como en la realidad (y no con el cielo que hay detrás, que mirando hacia abajo
// sería el de bajo el horizonte).
// Sin nubes: las del horizonte se verían como rayas verticales en la bruma. Y a la altura exacta
// del horizonte: un poco más arriba el cielo es más oscuro y se notaba una línea.
vec3 fogColor(vec3 rd) { return horizonColor(rd); }

float fogAmount(float t) {
    float fog = clamp((t - 0.45 * F.p0.w) / (0.55 * F.p0.w), 0.0, 1.0);
    return fog * fog;
}

// El mar no se funde con la bruma donde dejan de dibujarse los objetos: se ve hasta el horizonte,
// que sólo se difumina un poco en los últimos kilómetros (el aire de verdad).
bool isSea(Hit h) { return h.kind == -1 && !isValley() && F.p1.x > 0.0; }
float seaHaze(float t) { return 0.38 * smoothstep(800.0, 14000.0, t); }

// Una bombilla vista de frente (o en un reflejo): muchísimo más brillante que lo que ilumina, y algo más
// en el centro del globo que en el borde, donde el cristal se ve de canto.
vec3 bulbLight(Hit h, vec3 rd) { return h.albedo * 22.0 * mix(0.45, 1.0, max(-dot(h.n, rd), 0.0)); }

// Lo que se ve en una dirección con un solo impacto y sin más rebotes: para el reflejo del
// cristal, que es un rayo aparte del camino principal (el principal sigue a través).
vec3 shadeOnce(vec3 ro, vec3 rd, float travelled, float coneWidth, float weight, ivec2 pix, uint salt) {
    Hit h = intersectScene(ro, rd, travelled);
    if (h.kind == -3) return skyColor(rd);
    if (h.kind == 3) return bulbLight(h, rd);
    shadeSurface(h, rd, coneWidth + F.p0.z * h.t);
    if (h.glass) return vec3(0.02); // cristal visto en el reflejo de otro cristal: casi negro
    vec3 p = h.pos + h.n * (h.kind == -1 ? 0.01 : kEps);
    float fog = isSea(h) ? seaHaze(h.t) : fogAmount(h.t);
    vec3 amb, dif;
    bool restir = F.lightInfo.z != 0; // con ReSTIR, también aquí un solo rayo de sombra
    vec3 c = lighting(h, p, rd, weight * (1.0 - fog), !restir, amb, dif);
    if (restir) restirLights(h, p, rd, weight * (1.0 - fog), pix, false, salt, dif, c);
    c += amb + dif + h.emission;
    if (isSea(h)) c = c * (1.0 - h.refl) + seaReflection(reflect(rd, h.n), h.slopeVar) * h.refl; // su reflejo, aproximado
    return fog > 0.0 ? mix(c, fogColor(rd), fog) : c;
}
