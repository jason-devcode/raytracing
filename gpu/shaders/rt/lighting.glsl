// Luz directa: sol/luna y luces puntuales (con la rejilla de luces).
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// Por debajo de esto, una luz no cambia el píxel final ni en una fracción de nivel de gris:
// tras el tonemap (pendiente máxima ~1.6 con la exposición de noche) y el paso a sRGB
// (pendiente 12.92 en lo más oscuro), 3e-5 en lineal son ~0.16 niveles de 255 en el peor caso. Así no se lanza el rayo de sombra de una luz que
// ilumina algo casi negro (el interior del coche, los neumáticos) o un reflejo muy atenuado.
const float kInvisible = 3e-5;
float maxc(vec3 v) { return max(v.x, max(v.y, v.z)); }

// Devuelve la luz directa del sol/luna y los brillos; aparte, la luz ambiente y la difusa de
// las luces puntuales, que son las que oscurece la oclusión ambiental (del todo la ambiente y a
// medias la difusa: si no, de noche, con tan poca luz ambiente, apenas se notaría). Así la
// oclusión se calcula después, y sólo si su efecto se va a ver.
// weight: cuánto pesa este punto en el píxel final (el producto de reflectividades del camino,
// la niebla...). Las luces que no llegarían a notarse se saltan, con su rayo de sombra.
// Cuánto brillo especular tiene la superficie: el pasto casi nada (si no, con la normal hacia
// arriba, las puntas de las briznas brillaban blancas al sol); el resto, el de siempre.
// En el parque, además, casi todo es mate: la piedra, la madera, las hojas y el asfalto.
float specularScale(Hit h) {
    uint mat = h.obj >= 0 ? objs[h.obj].info.z : 0u;
    return mat == 5u || mat == 7u ? 0.08 : isPark() ? 0.15 : 1.0;
}

bool isWater(Hit h) { return h.kind == -1 && h.slopeVar.x > 0.0; } // su brillo del sol lo pone sunGlitter

// Luz puntual i sobre el punto p, sin sombra: dirección y distancia (hasta la superficie de la
// bombilla) y lo que aporta en difusa y en brillo. false si no llega (alcance, de espaldas).
bool pointLight(int i, Hit h, vec3 p, vec3 rd, out vec3 Ld, out float dist, out vec3 dif, out vec3 spec) {
    Ld = vec3(0); dist = 0.0; dif = vec3(0); spec = vec3(0);
    if (i < 0 || i >= F.lightInfo.x) return false;
    Light l = lights[i];
    vec3 Lv = l.pos.xyz - p;
    float d2 = dot(Lv, Lv), range = l.color.w;
    if (d2 > range * range) return false; // demasiado lejos: no aporta (y ahorra el rayo de sombra)
    float d = sqrt(d2);
    Ld = Lv / d;
    float nl = dot(h.n, Ld);
    if (nl <= 0.0) return false;
    // Caída con la distancia (1/d²), suavizada a cero en el alcance.
    float win = 1.0 - d2 / (range * range);
    vec3 lc = l.color.rgb * (win * win / (1.0 + d2));
    dif = h.albedo * nl * lc;
    spec = lc * (0.6 * specularScale(h) * pow64(max(0.0, dot(h.n, normalize(Ld - rd)))));
    dist = d - l.pos.w;
    return true;
}

// Al atardecer el sol se ve a través de la bruma, más ancho, y las sombras de los árboles llegan
// desde decenas de metros: con un sol puntual, la luz que pasa entre las hojas pintaba el suelo con
// recortes de borde duro. Cada píxel y fotograma mira un punto distinto del disco y el suavizado
// (DLSS o TAA) los promedia.
vec3 softSun(vec3 L) {
    if (F.prevRight.w < 0.5 && !physicalSky()) return L;
    uint seed = pcg(gl_GlobalInvocationID.x + 7919u * gl_GlobalInvocationID.y);
    vec2 u = fract(vec2(rand01(seed), rand01(seed)) + float(F.size.w & 1023) * vec2(0.7548776662, 0.5698402910));
    vec2 q = sqrt(u.x) * 0.013 * vec2(cos(6.2831853 * u.y), sin(6.2831853 * u.y));
    vec3 t = normalize(vec3(-L.z, 0.0, L.x));
    return normalize(L + t * q.x + cross(L, t) * q.y);
}

// pointLights = false: sin las luces puntuales (las pone ReSTIR, ver restirLights).
vec3 lighting(Hit h, vec3 p, vec3 rd, float weight, bool pointLights, out vec3 ambient, out vec3 diffuse) {
    // Luz ambiente: la del cielo, azulada (de día más que la del sol, que es cálida).
    ambient = h.albedo * ambientLight();
    diffuse = vec3(0);
    vec3 col = vec3(0);
    vec3 L = F.sunTime.xyz;
    float ndl = dot(h.n, L);
    if (ndl > 0.0) {
        vec3 c = h.albedo * ndl * F.sunColor.rgb + F.sunColor.rgb * ((isWater(h) ? 0.0 : 0.375) * specularScale(h) * pow64(max(0.0, dot(h.n, normalize(L - rd)))));
        if (maxc(c) * weight > kInvisible && !inShadow(p, softSun(L), INF)) col += c;
    }
    uint first, count;
    lightCell(p, first, count);
    for (uint k = 0u; pointLights && k < count; ++k) {
        int i = int(lightGrid[first + k]);
        vec3 Ld, dif, spec;
        float dist;
        if (!pointLight(i, h, p, rd, Ld, dist, dif, spec)) continue;
        if (maxc(dif + spec) * weight <= kInvisible || inShadow(p, Ld, dist)) continue;
        diffuse += dif;
        col += spec;
    }
    return col;
}
