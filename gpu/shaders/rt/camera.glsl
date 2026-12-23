// Cámara: dirección de los rayos primarios, proyección (motion vectors) y profundidad.
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// ---------------------------------------------------------------- cámara

vec3 rayDir(vec2 s) {
    vec2 ndc = vec2(s.x / float(F.size.x) * 2.0 - 1.0, 1.0 - s.y / float(F.size.y) * 2.0);
    return normalize(F.camFwd.xyz + F.camRight.xyz * (ndc.x * F.camPos.w * F.camFwd.w) +
                     F.camUp.xyz * (ndc.y * F.camPos.w));
}

// Proyección a píxeles con una cámara dada (sin jitter). false si queda detrás.
bool projectDir(vec3 d, vec3 fwd, vec3 right, vec3 up, float tanHalf, float aspect, out vec2 px) {
    float z = dot(d, fwd);
    if (z <= 1e-6) return false;
    vec2 ndc = vec2(dot(d, right) / (z * tanHalf * aspect), dot(d, up) / (z * tanHalf));
    px = vec2((ndc.x * 0.5 + 0.5) * float(F.size.x), (0.5 - ndc.y * 0.5) * float(F.size.y));
    return true;
}

float depth01(float viewZ) {
    float n = F.p1.y, f = F.p1.z;
    return clamp((f / (f - n)) * (1.0 - n / viewZ), 0.0, 1.0);
}
