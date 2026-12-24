// Intersecciones analíticas (esfera y caja unidad) y la struct Hit.
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// ---------------------------------------------------------------- intersecciones

// Esfera unidad en el origen, con la dirección sin normalizar (espacio del objeto).
// Devuelve la t del rayo original: al transformar el rayo, t no cambia.
bool unitSphere(vec3 o, vec3 d, out float t) {
    float len = length(d);
    vec3 dn = d / len;
    float b = dot(o, dn);
    vec3 perp = o - dn * b; // forma estable (Ray Tracing Gems, cap. 7)
    float disc = 1.0 - dot(perp, perp);
    t = INF;
    if (disc < 0.0) return false;
    float sq = sqrt(disc);
    t = (-b - sq) / len;
    if (t < kEps) t = (-b + sq) / len;
    return t >= kEps;
}

// Caja [-1, 1]^3 (la plataforma y los postes, escalados por su instancia). Método de las
// losas, con la dirección sin normalizar: la t es la del rayo original.
bool unitBox(vec3 o, vec3 d, out float t) {
    vec3 inv = 1.0 / d;
    vec3 t0 = (-1.0 - o) * inv, t1 = (1.0 - o) * inv;
    vec3 lo = min(t0, t1), hi = max(t0, t1);
    float tn = max(max(lo.x, lo.y), lo.z), tf = min(min(hi.x, hi.y), hi.z);
    t = tn >= kEps ? tn : tf;
    return tn <= tf && t >= kEps;
}
// Normal de la caja: la cara cuyo eje está más cerca de +-1.
vec3 boxNormal(vec3 p) {
    vec3 a = abs(p);
    return a.x > a.y && a.x > a.z ? vec3(sign(p.x), 0, 0) : (a.y > a.z ? vec3(0, sign(p.y), 0) : vec3(0, 0, sign(p.z)));
}
// Candidato de geometría procedural (caja AABB del BLAS): según el tipo de objeto, esfera o caja.
bool proceduralHit(rayQueryEXT q, out float t) {
    uint kind = objs[rayQueryGetIntersectionInstanceCustomIndexEXT(q, false)].info.x;
    vec3 o = rayQueryGetIntersectionObjectRayOriginEXT(q, false), d = rayQueryGetIntersectionObjectRayDirectionEXT(q, false);
    return kind == 2u ? unitBox(o, d, t) : unitSphere(o, d, t);
}

struct Hit {
    float t;
    vec3 pos, n, albedo;
    float refl, radius;
    int kind;   // -3 nada, -1 mar/suelo, 0 esfera, 1 malla, 2 caja, 3 bombilla
    int obj;    // índice en objs[]
    vec3 objPos; // punto del impacto en espacio del objeto (para la textura y los motion vectors)
    vec2 uv;     // coordenadas de textura (mallas)
    int tri;     // triángulo en los arrays globales (mallas)
    float scale; // escala objeto -> mundo (para pasar el ray cone a espacio del objeto)
    vec3 emission; // luz propia de la superficie (faros)
    vec4 tangent;  // tangente en el mundo (xyz) y signo de la bitangente (w); mallas
    vec3 nRefl;    // normal para el reflejo (la del barniz en la pintura); si no, la misma que n
    bool coat;     // hay barniz: reflejar con nRefl
    vec2 slopeVar; // mar: cuánto se inclinan las olas más finas que el píxel (varianza de la pendiente)
    bool glass;    // cristal: el rayo sigue a través
};
