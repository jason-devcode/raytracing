// Números aleatorios y oclusión ambiental trazada (RTAO).
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

// ---------------------------------------------------------------- oclusión ambiental (RTAO)
//
// ¿Cuánta luz "del entorno" llega a un punto? En un rincón, bajo la tetera o junto a un poste,
// la geometría cercana tapa parte del cielo y de los rebotes, y el punto se ve más oscuro.
// Se mide lanzando unos pocos rayos cortos al azar en el hemisferio de la normal: la
// fracción que choca con algo cercano es la oclusión. Es lo que el SSAO de los juegos
// aproxima con el buffer de profundidad, pero aquí con la geometría de verdad.
// Con 4 rayos por píxel sale ruido; como las direcciones cambian en cada fotograma, el TAA o
// DLSS lo promedian.
const int kAoRays = 4;
const float kAoRadius = 1.2;

uint pcg(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}
float rand01(inout uint seed) {
    seed = pcg(seed);
    return float(seed >> 8) * (1.0 / 16777216.0);
}

float ambientOcclusion(vec3 p, vec3 n, ivec2 pix, int sampleIndex) {
    uint seed = pcg(uint(pix.x) + pcg(uint(pix.y) + pcg(uint(F.size.w) * 4u + uint(sampleIndex))));
    // Base ortonormal alrededor de la normal.
    vec3 t = normalize(cross(abs(n.y) < 0.99 ? vec3(0, 1, 0) : vec3(1, 0, 0), n));
    vec3 b = cross(n, t);
    float occlusion = 0.0;
    for (int i = 0; i < kAoRays; ++i) {
        // Dirección al azar con distribución coseno (más rayos cerca de la normal: pesan más).
        float u1 = rand01(seed), u2 = rand01(seed);
        float r = sqrt(u1), phi = 6.2831853 * u2;
        vec3 dir = t * (r * cos(phi)) + b * (r * sin(phi)) + n * sqrt(max(0.0, 1.0 - u1));
        rayQueryEXT q;
        rayQueryInitializeEXT(q, tlas, gl_RayFlagsTerminateOnFirstHitEXT, kMaskSolid, p, kEps, dir, kAoRadius);
        while (rayQueryProceedEXT(q)) {
            if (rayQueryGetIntersectionTypeEXT(q, false) == gl_RayQueryCandidateIntersectionAABBEXT) {
                float th;
                if (proceduralHit(q, th) && th < kAoRadius) rayQueryGenerateIntersectionEXT(q, th);
            }
        }
        if (rayQueryGetIntersectionTypeEXT(q, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
            // Lo que está muy cerca ocluye del todo; lo que está al borde del radio, poco.
            float th = rayQueryGetIntersectionTEXT(q, true);
            occlusion += 1.0 - th / kAoRadius;
        }
    }
    return 1.0 - occlusion / float(kAoRays);
}
