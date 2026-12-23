#include "raytracer.h"
#include "simd.h"
#include "textures.h"
#include <cstdint>
#include <limits>

static float gViewDist = 80.0f; // distancia de visión del mundo infinito; más allá sólo hay niebla
static constexpr float kInf = std::numeric_limits<float>::infinity();
static constexpr float kEps = 1e-3f;
static constexpr int kMaxBounces = 3;

// ---------------------------------------------------------------- Cámara

Camera Camera::lookAt(Vec3 pos, Vec3 target, float fovYDeg, float aspect) {
    Camera c;
    c.pos = pos;
    c.forward = normalize(target - pos);
    c.right = normalize(cross(c.forward, Vec3(0, 1, 0)));
    c.up = cross(c.right, c.forward);
    c.tanHalfFovY = std::tan(fovYDeg * 0.5f * 3.14159265f / 180.0f);
    c.aspect = aspect;
    return c;
}

Vec3 Camera::rayDir(float sx, float sy, int w, int h) const {
    float ndcX = sx / float(w) * 2.0f - 1.0f;
    float ndcY = 1.0f - sy / float(h) * 2.0f;
    return normalize(forward + right * (ndcX * tanHalfFovY * aspect) + up * (ndcY * tanHalfFovY));
}

bool Camera::projectDir(const Vec3& d, int w, int h, float& px, float& py) const {
    float z = dot(d, forward);
    if (z <= 1e-6f) return false;
    float ndcX = dot(d, right) / (z * tanHalfFovY * aspect);
    float ndcY = dot(d, up) / (z * tanHalfFovY);
    px = (ndcX * 0.5f + 0.5f) * float(w);
    py = (0.5f - ndcY * 0.5f) * float(h);
    return true;
}

bool Camera::project(const Vec3& p, int w, int h, float& px, float& py) const {
    return projectDir(p - pos, w, h, px, py);
}

float Camera::depth01(float viewZ) const {
    // La misma fórmula que usa una matriz de proyección perspectiva estándar (D3D/Vulkan).
    float d = (farZ / (farZ - nearZ)) * (1.0f - nearZ / viewZ);
    return std::clamp(d, 0.0f, 1.0f);
}

Camera orbitCamera(float t, float aspect) {
    float a = t * 0.25f;
    Vec3 pos(std::cos(a) * 7.0f, 2.2f + std::sin(t * 0.3f) * 0.6f, std::sin(a) * 7.0f);
    return Camera::lookAt(pos, Vec3(0, 0.8f, 0), 50.0f, aspect);
}

// ---------------------------------------------------------------- Escena

static const Mesh* gSceneMesh = nullptr;
static float gTeapotRatio = 0.0f;

// Datos de la malla que hacen falta para colocar teteras en las casillas.
struct MeshInfo {
    Vec3 pivot;          // centro de la base
    Vec3 boxCenter;      // centro de la caja (= pivot + (0, altura/2, 0))
    float rxz = 1.0f;    // radio horizontal al girar alrededor del pivote
    float height = 1.0f;
    float boundRadius = 1.0f; // esfera envolvente desde boxCenter
};
static MeshInfo gMeshInfo;

void setSceneMesh(const Mesh* mesh) {
    gSceneMesh = mesh;
    if (!mesh) return;
    Vec3 lo = mesh->boundsMin(), hi = mesh->boundsMax();
    gMeshInfo.pivot = Vec3(0.5f * (lo.x + hi.x), lo.y, 0.5f * (lo.z + hi.z));
    gMeshInfo.boxCenter = (lo + hi) * 0.5f;
    gMeshInfo.rxz = mesh->maxRadiusXZ(gMeshInfo.pivot);
    gMeshInfo.height = hi.y - lo.y;
    gMeshInfo.boundRadius = 0.5f * length(hi - lo);
}
void setGridTeapots(float ratio) { gTeapotRatio = std::clamp(ratio, 0.0f, 1.0f); }
float gridTeapots() { return gTeapotRatio; }
void setViewDistance(float d) { gViewDist = std::max(10.0f, d); }
float viewDistance() { return gViewDist; }

Scene Scene::at(float t, bool sea) {
    Scene s;
    s.sunDir = normalize(Vec3(0.5f, 0.8f, 0.3f));
    s.ocean.time = t;
    s.ocean.amp = sea ? 1.0f : 0.0f;
    // Esfera grande de espejo en el centro.
    s.spheres.push_back({Vec3(0, 1.0f, 0), 1.0f, Vec3(0.9f, 0.9f, 0.9f), 0.85f});
    // Dos esferas mate que se mueven: así hay motion vectors de objetos, no sólo de cámara.
    s.spheres.push_back({Vec3(std::cos(t) * 2.6f, 0.5f, std::sin(t) * 2.6f), 0.5f, Vec3(0.9f, 0.25f, 0.2f), 0.05f});
    s.spheres.push_back({Vec3(-2.2f, 0.6f + std::fabs(std::sin(t * 2.0f)) * 1.2f, 1.4f), 0.6f, Vec3(0.2f, 0.45f, 0.95f), 0.2f});
    // Esferas pequeñas estáticas: detalle fino que se pierde a baja resolución.
    for (int i = 0; i < 12; ++i) {
        float a = float(i) / 12.0f * 6.2831853f;
        s.spheres.push_back({Vec3(std::cos(a) * 4.2f, 0.15f, std::sin(a) * 4.2f), 0.15f,
                             Vec3(0.9f, 0.8f, 0.2f), 0.6f});
    }
    // Si hay una malla (.obj), ocupa el centro de la plaza en lugar de la gran esfera espejo.
    if (gSceneMesh) {
        s.spheres.erase(s.spheres.begin());
        MeshInstance& m = s.meshInst;
        m.mesh = gSceneMesh;
        Vec3 lo = gSceneMesh->boundsMin(), hi = gSceneMesh->boundsMax(), ext = hi - lo;
        m.scale = 3.2f / std::max(ext.x, ext.z); // unas 3.2 unidades de ancho
        m.pivot = Vec3(0.5f * (lo.x + hi.x), lo.y, 0.5f * (lo.z + hi.z)); // centro de la base
        m.yaw = 0.3f * t; // gira despacio
        // Flota: la base queda un poco hundida bajo la ola que tiene debajo.
        m.pos = Vec3(0.0f, ocean::height(0.0f, 0.0f, s.ocean) - 0.15f * ext.y * m.scale * (sea ? 1.0f : 0.0f), 0.0f);
        m.boundCenter = m.toWorld((lo + hi) * 0.5f);
        m.boundRadius = 0.5f * length(ext) * m.scale * 1.001f;
    }
    // Todas flotan: su altura sube y baja con la ola que tienen debajo.
    for (Sphere& sp : s.spheres) sp.center.y += ocean::height(sp.center.x, sp.center.z, s.ocean);
    s.pack();
    return s;
}

void Scene::pack() {
    size_t n = (spheres.size() + 15) / 16 * 16;
    cx.assign(n, 0.0f);
    cy.assign(n, -1000.0f);
    cz.assign(n, 0.0f);
    r2.assign(n, -1.0f); // radio² negativo: el discriminante nunca es >= 0
    for (size_t i = 0; i < spheres.size(); ++i) {
        cx[i] = spheres[i].center.x;
        cy[i] = spheres[i].center.y;
        cz[i] = spheres[i].center.z;
        r2[i] = spheres[i].radius * spheres[i].radius;
    }
    // Esfera envolvente: centro de la caja que las contiene, radio hasta la más lejana.
    Vec3 lo(1e30f, 1e30f, 1e30f), hi(-1e30f, -1e30f, -1e30f);
    for (const Sphere& sp : spheres) {
        lo = Vec3(std::min(lo.x, sp.center.x - sp.radius), std::min(lo.y, sp.center.y - sp.radius),
                  std::min(lo.z, sp.center.z - sp.radius));
        hi = Vec3(std::max(hi.x, sp.center.x + sp.radius), std::max(hi.y, sp.center.y + sp.radius),
                  std::max(hi.z, sp.center.z + sp.radius));
    }
    boundCenter = (lo + hi) * 0.5f;
    boundRadius = 0;
    for (const Sphere& sp : spheres) boundRadius = std::max(boundRadius, length(sp.center - boundCenter) + sp.radius);
    boundRadius *= 1.001f;
}

// ---------------------------------------------------------------- Intersecciones

struct Hit {
    float t = kInf;
    Vec3 pos, normal, albedo;
    float reflectivity = 0;
    float radius = 0;     // radio de la esfera impactada (para el ray cone)
    // -1 = suelo, -2 = esfera del mundo infinito, -4 = malla de la plaza, -5 = tetera del
    // mundo infinito, >= 0 = esfera de la plaza
    int sphereIndex = -1;
    int cellX = 0, cellZ = 0; // casilla, si es una esfera del mundo infinito
    Vec3 center;              // centro de la esfera (las texturas van pegadas a ella)
    Vec3 uvDir;               // tetera: dirección del punto en espacio del objeto (para la textura)
    uint32_t texSeed = 0;     // semilla de su textura procedural
};

// ---------------------------------------------------------------- Mundo infinito
//
// El suelo se divide en casillas de kCell x kCell. Cada casilla puede tener UNA esfera,
// y si la tiene, cómo es se decide con un hash de sus coordenadas (ix, iz): siempre sale
// lo mismo para la misma casilla, así que el mundo es infinito y no se guarda en memoria.
//
// Cada esfera cabe entera dentro de su casilla (vista desde arriba). Eso permite recorrer
// sólo las casillas que atraviesa el rayo, en orden, con un DDA (el mismo algoritmo que
// usaba Wolfenstein 3D): la primera esfera que se toca es la más cercana. Coste: unas
// pocas casillas por rayo, da igual cuántas esferas haya en el mundo.

static constexpr float kCell = 3.0f;       // tamaño de casilla
// Ninguna esfera sale de la "losa" kGridBottom <= y <= kGridTop (cuenta con las olas).
static constexpr float kGridBottom = -kWaveAmp;
static constexpr float kGridTop = 4.0f + kWaveAmp;
static constexpr float kPlazaRadius = 8.0f; // círculo central reservado para la escena fija

struct GridSphere {
    Vec3 center;
    float radius;
    Vec3 albedo;
    float reflectivity;
    int ix = 0, iz = 0; // casilla (para recalcular su posición en el fotograma anterior)
    // Si la casilla tiene una tetera: center/radius son su esfera envolvente, e inst dice
    // dónde está, cómo de grande y cuánto ha girado. tri/u/v: el triángulo impactado.
    bool teapot = false;
    MeshInstance inst;
    int tri = 0;
    float u = 0, v = 0;
};

// Un hash "caro" por casilla, y de él cada valor aleatorio con una mezcla barata
// (1 multiplicación + 2 desplazamientos), en vez de un hash completo por cada valor.
static uint32_t cellHash(int x, int z) {
    uint32_t h = uint32_t(x) * 0x8da6b343u ^ uint32_t(z) * 0xd8163841u;
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
    return h;
}
// Semilla de textura para las esferas de la plaza (las del mundo infinito usan cellHash).
static uint32_t plazaTexSeed(int index) { return tex::mix(uint32_t(index) * 0x9e3779b9u + 0x1234567u); }

static float rndFrom(uint32_t base, uint32_t seed) {
    uint32_t h = base + seed * 0x9e3779b9u;
    h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12;
    return float(h >> 8) * (1.0f / 16777216.0f); // [0, 1)
}

// ¿Hay esfera en la casilla (ix, iz)? Si la hay, su posición y radio.
// Esto se llama en CADA casilla que atraviesa un rayo, así que sólo calcula la geometría;
// el material (color, brillo) se calcula aparte y sólo si el rayo la toca.
static bool gridSphereAt(int ix, int iz, const Ocean& oc, GridSphere& s) {
    float cx = (float(ix) + 0.5f) * kCell, cz = (float(iz) + 0.5f) * kCell;
    if (cx * cx + cz * cz < kPlazaRadius * kPlazaRadius) return false; // la plaza central queda libre
    const uint32_t base = cellHash(ix, iz);
    auto rnd = [base](uint32_t seed) { return rndFrom(base, seed); };
    if (rnd(1) > 0.45f) return false;                           // ~45 % de casillas ocupadas
    s.radius = 0.3f + 0.7f * rnd(2);
    float room = 0.5f * kCell - s.radius; // cuánto puede desplazarse sin salirse de la casilla
    s.center.x = cx + (rnd(3) * 2.0f - 1.0f) * room;
    s.center.z = cz + (rnd(4) * 2.0f - 1.0f) * room;
    bool floating = rnd(5) < 0.2f;
    float hover = floating ? 0.5f + 1.5f * rnd(6) : 0.0f;
    s.ix = ix;
    s.iz = iz;
    s.teapot = gSceneMesh && rnd(9) < gTeapotRatio;
    if (!s.teapot) {
        // Flota sobre la ola que tiene debajo (las "voladoras", algo por encima).
        s.center.y = s.radius + hover + ocean::height(s.center.x, s.center.z, oc);
        return true;
    }
    // Tetera: su radio horizontal (al girar) cabe en la casilla, igual que el de una esfera.
    const float rxz = std::min(0.45f + 0.95f * rnd(2), 1.4f);
    room = 0.5f * kCell - rxz;
    s.center.x = cx + (rnd(3) * 2.0f - 1.0f) * room;
    s.center.z = cz + (rnd(4) * 2.0f - 1.0f) * room;
    MeshInstance& m = s.inst;
    m.mesh = gSceneMesh;
    m.pivot = gMeshInfo.pivot;
    m.scale = rxz / gMeshInfo.rxz;
    m.yaw = rnd(10) * 6.2831853f + (rnd(11) - 0.5f) * 1.2f * oc.time; // cada una gira a su ritmo
    const float h = gMeshInfo.height * m.scale;
    m.pos = Vec3(s.center.x, ocean::height(s.center.x, s.center.z, oc) - 0.15f * h * oc.amp + hover, s.center.z);
    // Esfera envolvente: el centro de la caja está justo encima del pivote, así que no
    // depende del giro.
    s.center.y = m.pos.y + (gMeshInfo.boxCenter.y - gMeshInfo.pivot.y) * m.scale;
    s.radius = gMeshInfo.boundRadius * m.scale * 1.01f;
    m.boundCenter = s.center;
    m.boundRadius = s.radius;
    return true;
}

static void gridSphereMaterial(int ix, int iz, GridSphere& s) {
    const uint32_t base = cellHash(ix, iz);
    auto rnd = [base](uint32_t seed) { return rndFrom(base, seed); };
    // Color: tonos saturados a partir de un "matiz" aleatorio.
    float hue = rnd(7) * 6.2831853f;
    s.albedo = Vec3(0.55f + 0.4f * std::cos(hue), 0.55f + 0.4f * std::cos(hue + 2.094f),
                    0.55f + 0.4f * std::cos(hue + 4.189f));
    float m = rnd(8);
    s.reflectivity = m < 0.25f ? 0.85f : 0.05f + 0.2f * m; // una de cada cuatro, espejo
    if (s.reflectivity > 0.5f) s.albedo = Vec3(0.9f, 0.9f, 0.9f);
}

// Intersección rayo-esfera escalar (misma fórmula estable que la versión SIMD).
static bool raySphere(const Vec3& ro, const Vec3& rd, const Vec3& c, float r, float& t) {
    Vec3 oc = ro - c;
    float b = dot(oc, rd);
    Vec3 perp = oc - rd * b;
    float disc = r * r - dot(perp, perp);
    if (disc < 0) return false;
    float sq = std::sqrt(disc);
    t = -b - sq;
    if (t < kEps) t = -b + sq;
    return t >= kEps;
}

// Recorre con DDA las casillas que atraviesa el rayo entre tMin y tMax.
// anyHit = true: para en la primera esfera (rayos de sombra).
static bool gridTrace(const Ocean& oc, const Vec3& ro, const Vec3& rd, float tMin, float tMax, bool anyHit,
                      float& tHit, GridSphere& hitSphere) {
    // 1) Recortar el rayo a la "losa" kGridBottom <= y <= kGridTop: fuera de ella no hay esferas.
    if (std::fabs(rd.y) < 1e-7f) {
        if (ro.y < kGridBottom || ro.y > kGridTop) return false;
    } else {
        float t0 = (kGridBottom - ro.y) / rd.y, t1 = (kGridTop - ro.y) / rd.y;
        if (t0 > t1) std::swap(t0, t1);
        tMin = std::max(tMin, t0);
        tMax = std::min(tMax, t1);
    }
    tMax = std::min(tMax, gViewDist);
    if (tMin >= tMax) return false;

    // 2) Casilla de partida y cuánto avanza t al cruzar una casilla en x y en z.
    Vec3 p = ro + rd * tMin;
    int ix = int(std::floor(p.x / kCell)), iz = int(std::floor(p.z / kCell));
    const int stepX = rd.x > 0 ? 1 : -1, stepZ = rd.z > 0 ? 1 : -1;
    const float inf = std::numeric_limits<float>::infinity();
    float dX = std::fabs(rd.x) > 1e-9f ? kCell / std::fabs(rd.x) : inf;
    float dZ = std::fabs(rd.z) > 1e-9f ? kCell / std::fabs(rd.z) : inf;
    float nextX = std::fabs(rd.x) > 1e-9f ? tMin + ((float(ix + (stepX > 0)) * kCell) - p.x) / rd.x : inf;
    float nextZ = std::fabs(rd.z) > 1e-9f ? tMin + ((float(iz + (stepZ > 0)) * kCell) - p.z) / rd.z : inf;

    // 3) Avanzar casilla a casilla.
    float t = tMin;
    for (int steps = 0; steps < 1024 && t < tMax; ++steps) {
        GridSphere s;
        float th;
        if (gridSphereAt(ix, iz, oc, s) && raySphere(ro, rd, s.center, s.radius, th) && (s.teapot || th < tMax)) {
            bool hitIt = !s.teapot;
            if (s.teapot) { // la esfera era sólo la envolvente: ahora, el BVH de la tetera
                const MeshInstance& m = s.inst;
                hitIt = m.mesh->intersect(m.toObject(ro), m.dirToObject(rd), tMax, anyHit, th, s.tri, s.u, s.v);
            }
            if (hitIt && (anyHit || th >= t - 1e-3f)) { // el impacto cae en esta casilla: es el más cercano
                tHit = th;
                if (!anyHit) gridSphereMaterial(ix, iz, s); // las sombras no necesitan el color
                hitSphere = s;
                return true;
            }
        }
        if (nextX < nextZ) { t = nextX; nextX += dX; ix += stepX; }
        else               { t = nextZ; nextZ += dZ; iz += stepZ; }
    }
    return false;
}

// Intersección de UN rayo contra W esferas a la vez (W = 1, 8 o 16 según simd.h).
//
// Es la misma fórmula que la versión escalar, escrita con vfloat:
//   |ro + t*rd - c|^2 = r^2, con |rd| = 1
//   b = dot(oc, rd);  perp = oc - rd*b;  disc = r² - |perp|²
// El discriminante "de libro" (b*b - c) pierde precisión en float cuando la esfera es
// pequeña y está lejos; esta forma (Ray Tracing Gems, cap. 7) es estable.
// Devuelve, por carril, la t del impacto (o algo < kEps si no hay) y la máscara de impactos.
struct RaySimd {
    simd::vfloat ox, oy, oz, dx, dy, dz;
    RaySimd(const Vec3& ro, const Vec3& rd)
        : ox(simd::set1(ro.x)), oy(simd::set1(ro.y)), oz(simd::set1(ro.z)),
          dx(simd::set1(rd.x)), dy(simd::set1(rd.y)), dz(simd::set1(rd.z)) {}
};

static inline simd::vmask hitSpheres(const Scene& s, size_t k, const RaySimd& r, simd::vfloat& t) {
    using namespace simd;
    vfloat ocx = r.ox - load(&s.cx[k]), ocy = r.oy - load(&s.cy[k]), ocz = r.oz - load(&s.cz[k]);
    vfloat b = fmadd(ocx, r.dx, fmadd(ocy, r.dy, ocz * r.dz));
    vfloat px = ocx - r.dx * b, py = ocy - r.dy * b, pz = ocz - r.dz * b;
    vfloat disc = load(&s.r2[k]) - fmadd(px, px, fmadd(py, py, pz * pz));
    vmask hit = disc >= set1(0.0f);
    vfloat sq = sqrt(max(disc, set1(0.0f)));
    vfloat eps = set1(kEps);
    vfloat t0 = -b - sq, t1 = sq - b;
    t = select(t0 >= eps, t0, t1); // si el impacto cercano está detrás, probamos el lejano
    return hit & (t >= eps);
}

// ---------------------------------------------------------------- Intersección con el mar
//
// El mar no es un plano: y = H(x, z). No hay fórmula cerrada para cortar un rayo con una
// suma de senos, pero sabemos que la superficie está entre y = +A e y = -A. Así que:
//   1) tA = donde el rayo cruza y = +A  (ahí seguro que está POR ENCIMA del agua)
//      tB = donde cruza y = -A          (ahí seguro que está POR DEBAJO)
//   2) Desde tA avanzamos con pasos SEGUROS: si estamos f por encima del agua y la ola
//      puede subir como mucho kMaxSlope por unidad, con un paso de f/(velocidad máxima de
//      acercamiento) es imposible cruzarla. Así nunca nos saltamos el PRIMER cruce (en
//      rayos rasantes puede haber varios). Es la idea del "sphere tracing".
//   3) Si tras unos pasos aún no hemos llegado, se afina con "regula falsi": trazar la recta entre
//      los dos puntos, ver de qué lado cae, y quedarnos con el tramo que contiene el cruce.
//      Variante de Illinois: si el mismo extremo se queda quieto dos veces seguidas, se
//      divide su valor a la mitad. Sin esto, en rayos casi rasantes un extremo no se mueve
//      nunca y el método apenas avanza.
// A lo lejos (LOD) basta con el plano y = 0: la diferencia no se ve, y las olas siguen
// apareciendo gracias a las normales.
static constexpr float kWaterLodDist = 45.0f;
static constexpr int kWaterIters = 4;        // regula falsi final
static constexpr int kWaterMarch = 12;       // pasos seguros como máximo
static constexpr float kWaterClose = 0.003f; // a esta distancia del agua, ya hemos llegado

// f(t) = altura del rayo - altura del mar. > 0: por encima del agua.
static float waterGap(const Ocean& oc, const Vec3& ro, const Vec3& rd, float t) {
    return ro.y + rd.y * t - ocean::height(ro.x + rd.x * t, ro.z + rd.z * t, oc);
}

// travelled: distancia ya recorrida desde la cámara por este camino (rebotes anteriores).
// El LOD se decide con la distancia TOTAL: si un rayo reflejado sale de un trozo de mar
// lejano (que se trató como plano liso), debe seguir viendo ese mismo plano liso.
static bool intersectWater(const Ocean& oc, const Vec3& ro, const Vec3& rd, float tMax, float& tHit,
                           float travelled = 0.0f) {
    if (rd.y > -1e-6f) return false; // sólo rayos que bajan
    const float A = kWaveAmp * oc.amp;
    float tFlat = -ro.y / rd.y;
    if (A <= 0.0f || travelled + tFlat > kWaterLodDist) { // sin olas, o lejos: plano y = 0
        tHit = tFlat;
        return tHit > kEps && tHit < tMax;
    }
    float tA = std::max((A - ro.y) / rd.y, 0.0f), tB = (-A - ro.y) / rd.y;
    if (tA >= tMax) return false;
    // Pasos seguros. approach = lo máximo que el rayo puede acercarse al agua por unidad de t.
    const float approach = 1.25f * (-rd.y + ocean::kMaxSlope * oc.amp * std::sqrt(rd.x * rd.x + rd.z * rd.z));
    float fA = waterGap(oc, ro, rd, tA);
    for (int i = 0; i < kWaterMarch && fA > kWaterClose && tA < tB; ++i) {
        tA = std::min(tA + fA / approach, tB);
        fA = waterGap(oc, ro, rd, tA);
    }
    if (fA <= kWaterClose) { // ya estamos sobre la superficie
        tHit = tA;
        return tHit > kEps && tHit < tMax;
    }
    float fB = waterGap(oc, ro, rd, tB);
    float t = tFlat;
    int side = 0; // qué extremo se movió la última vez (+1 = A, -1 = B)
    for (int i = 0; i < kWaterIters; ++i) {
        float den = fA - fB;
        t = den > 1e-7f ? tA + (tB - tA) * fA / den : 0.5f * (tA + tB);
        float f = waterGap(oc, ro, rd, t);
        if (f > 0.0f) {
            tA = t; fA = f;
            if (side == +1) fB *= 0.5f; // B lleva quieto dos pasos: Illinois
            side = +1;
        } else {
            tB = t; fB = f;
            if (side == -1) fA *= 0.5f;
            side = -1;
        }
    }
    tHit = t;
    return tHit > kEps && tHit < tMax;
}

static bool intersect(const Scene& scene, const Vec3& ro, const Vec3& rd, Hit& hit, float travelled = 0.0f) {
    RaySimd r(ro, rd);
    int best = -1;
    float tb;
    const bool nearPlaza = raySphere(ro, rd, scene.boundCenter, scene.boundRadius, tb);
    for (size_t k = 0; nearPlaza && k < scene.cx.size(); k += simd::W) {
        simd::vfloat t;
        simd::vmask m = hitSpheres(scene, k, r, t);
        m = m & (t < simd::set1(hit.t)); // aparte: t se escribe dentro de hitSpheres
        if (uint32_t bits = simd::bits(m)) { // algún carril impacta: buscamos el más cercano
            alignas(64) float ts[simd::W];
            simd::store(ts, t);
            for (; bits; bits &= bits - 1) {
                int lane = __builtin_ctz(bits);
                if (ts[lane] < hit.t) { hit.t = ts[lane]; best = int(k) + lane; }
            }
        }
    }
    if (best >= 0) {
        const Sphere& s = scene.spheres[best];
        hit.pos = ro + rd * hit.t;
        hit.normal = normalize(hit.pos - s.center);
        hit.albedo = s.albedo;
        hit.reflectivity = s.reflectivity;
        hit.radius = s.radius;
        hit.sphereIndex = best;
        hit.center = s.center;
        hit.texSeed = plazaTexSeed(best);
    }
    // La malla (.obj): el rayo se pasa al espacio del objeto y se recorre su BVH.
    const MeshInstance& mi = scene.meshInst;
    if (mi.mesh && raySphere(ro, rd, mi.boundCenter, mi.boundRadius, tb)) {
        float tm, u, v;
        int tri;
        if (mi.mesh->intersect(mi.toObject(ro), mi.dirToObject(rd), hit.t, false, tm, tri, u, v)) {
            hit.t = tm;
            hit.pos = ro + rd * tm;
            hit.normal = mi.normalToWorld(mi.mesh->normalAt(tri, u, v));
            hit.albedo = mi.albedo;
            hit.reflectivity = mi.reflectivity;
            hit.sphereIndex = -4;
        }
    }
    // Suelo: el mar (o el tablero plano si está desactivado). Su color, normal final y
    // reflejo se calculan al sombrear (shadeBounce), cuando ya se conoce el ray cone.
    float tw;
    if (intersectWater(scene.ocean, ro, rd, hit.t, tw, travelled)) {
        hit.t = tw;
        hit.pos = ro + rd * tw;
        hit.normal = Vec3(0, 1, 0);
        hit.reflectivity = 0.1f;
        hit.sphereIndex = -1;
    }
    // Mundo infinito: sólo hace falta buscar hasta el impacto más cercano encontrado.
    float tg;
    GridSphere gs;
    if (gridTrace(scene.ocean, ro, rd, kEps, hit.t, false, tg, gs) && tg < hit.t) {
        hit.t = tg;
        hit.pos = ro + rd * tg;
        hit.albedo = gs.albedo;
        hit.reflectivity = gs.reflectivity;
        hit.radius = gs.radius;
        hit.center = gs.center;
        hit.texSeed = cellHash(gs.ix, gs.iz);
        hit.cellX = gs.ix;
        hit.cellZ = gs.iz;
        if (gs.teapot) {
            hit.normal = gs.inst.normalToWorld(gs.inst.mesh->normalAt(gs.tri, gs.u, gs.v));
            hit.uvDir = normalize(gs.inst.toObject(hit.pos) - gMeshInfo.boxCenter);
            hit.sphereIndex = -5;
        } else {
            hit.normal = normalize(hit.pos - gs.center);
            hit.sphereIndex = -2;
        }
    }
    return hit.t < kInf;
}

// Rayo de sombra: basta con saber si ALGUNA esfera lo corta (no hace falta la más cercana).
static bool inShadow(const Scene& scene, const Vec3& p, const Vec3& toLight) {
    RaySimd r(p, toLight);
    float tb;
    const bool nearPlaza = raySphere(p, toLight, scene.boundCenter, scene.boundRadius, tb);
    for (size_t k = 0; nearPlaza && k < scene.cx.size(); k += simd::W) {
        simd::vfloat t;
        if (simd::bits(hitSpheres(scene, k, r, t))) return true;
    }
    const MeshInstance& mi = scene.meshInst;
    if (mi.mesh && raySphere(p, toLight, mi.boundCenter, mi.boundRadius, tb)) {
        float tm, u, v;
        int tri;
        if (mi.mesh->intersect(mi.toObject(p), mi.dirToObject(toLight), kInf, true, tm, tri, u, v)) return true;
    }
    float tg;
    GridSphere gs;
    return gridTrace(scene.ocean, p, toLight, kEps, kInf, true, tg, gs);
}

// ---------------------------------------------------------------- Textura del suelo filtrada
//
// Sin filtrar, cada píxel toma UN punto del tablero. A lo lejos, un píxel cubre muchas
// casillas y ese punto es casi aleatorio: sale ruido y efecto muaré (aliasing).
// La solución correcta es promediar el tablero sobre toda la zona que cubre el píxel.
//
// Para un tablero hay fórmula exacta (Inigo Quilez, "filtered checkerboard"): la integral
// de una onda cuadrada sobre un intervalo de anchura w es una onda triangular, así que el
// promedio de la casilla se calcula sin bucles, en x y en z por separado.
static float checkerFiltered(float x, float z, float wx, float wz) {
    auto tri = [](float v) { return std::fabs(v - std::floor(v) - 0.5f); };
    wx = std::max(wx, 1e-4f);
    wz = std::max(wz, 1e-4f);
    float ix = 2.0f * (tri((x - 0.5f * wx) * 0.5f) - tri((x + 0.5f * wx) * 0.5f)) / wx;
    float iz = 2.0f * (tri((z - 0.5f * wz) * 0.5f) - tri((z + 0.5f * wz) * 0.5f)) / wz;
    return 0.5f - 0.5f * ix * iz; // 0 = casilla oscura, 1 = casilla clara, 0.5 = promedio
}

// Color del suelo en `pos`, visto con un rayo `rd` cuyo cono mide `coneWidth` al llegar.
static Vec3 floorAlbedo(const Vec3& pos, const Vec3& rd, float coneWidth) {
    const Vec3 dark(0.12f, 0.12f, 0.14f), light(0.85f, 0.85f, 0.85f);
    const float cells = 2.0f; // casillas por unidad de mundo (casillas de 0.5)
    float x = pos.x * cells, z = pos.z * cells;
    float c;
    if (coneWidth <= 0.0f) { // sin filtrar: un único punto
        c = ((int(std::floor(x)) + int(std::floor(z))) & 1) ? 1.0f : 0.0f;
    } else {
        // ANISOTROPÍA: el círculo del cono se proyecta en el suelo como una elipse.
        //   eje menor: perpendicular a la mirada, mide coneWidth
        //   eje mayor: en la dirección de la mirada, mide coneWidth / |rd.y|
        // Cuanto más rasante es el rayo (rd.y -> 0), más alargada es la elipse.
        // Se filtra con la caja que envuelve a esa elipse, separada en x y z.
        float a = coneWidth / std::max(std::fabs(rd.y), 1e-3f); // eje mayor
        float b = coneWidth;                                     // eje menor
        float hl = std::sqrt(rd.x * rd.x + rd.z * rd.z);
        float ux = hl > 1e-6f ? rd.x / hl : 1.0f, uz = hl > 1e-6f ? rd.z / hl : 0.0f;
        float wx = std::sqrt(a * a * ux * ux + b * b * uz * uz);
        float wz = std::sqrt(a * a * uz * uz + b * b * ux * ux);
        c = checkerFiltered(x, z, wx * cells, wz * cells);
    }
    return lerp(dark, light, c);
}

// x^64 con 6 multiplicaciones (std::pow es mucho más caro).
static float pow64(float x) {
    x *= x; x *= x; x *= x; x *= x; x *= x; x *= x;
    return x;
}

static Vec3 sky(const Vec3& rd, const Vec3& sunDir) {
    float t = std::clamp(rd.y * 0.5f + 0.5f, 0.0f, 1.0f);
    Vec3 col = lerp(Vec3(0.9f, 0.85f, 0.8f), Vec3(0.25f, 0.45f, 0.85f), t);
    float sun = dot(rd, sunDir);
    // El disco del sol sólo aporta algo cuando el rayo apunta casi exactamente a él
    // (0.98^400 ≈ 0.0003), así que nos ahorramos el pow en el resto del cielo.
    if (sun > 0.98f) col += Vec3(1.0f, 0.9f, 0.7f) * (std::pow(sun, 400.0f) * 8.0f);
    return col;
}

// Aspecto del agua en un impacto: normal de las olas (filtrada con el ray cone), color de
// agua profunda, espuma en las crestas y cuánto refleja según el ángulo (Fresnel).
static void shadeWater(const Ocean& oc, Hit& h, const Vec3& rd, float coneWidth) {
    h.normal = ocean::normal(h.pos.x, h.pos.z, oc, coneWidth);
    // Fresnel (aproximación de Schlick): el agua refleja ~2 % mirando hacia abajo y casi
    // todo en ángulo rasante. Por eso el mar a lo lejos es un espejo del cielo.
    float cosI = std::clamp(-dot(rd, h.normal), 0.0f, 1.0f);
    float m = 1.0f - cosI, m2 = m * m;
    h.reflectivity = 0.02f + 0.98f * m2 * m2 * m;
    // Agua profunda, un poco más clara y verdosa en las crestas, y espuma en las más altas.
    float crest = std::clamp(ocean::height(h.pos.x, h.pos.z, oc) / (kWaveAmp * oc.amp), -1.0f, 1.0f);
    Vec3 deep(0.01f, 0.05f, 0.08f), shallow(0.03f, 0.16f, 0.17f);
    h.albedo = lerp(deep, shallow, 0.5f + 0.5f * crest);
    float foam = std::clamp((crest - 0.72f) / 0.25f, 0.0f, 1.0f);
    foam *= foam;
    h.albedo = lerp(h.albedo, Vec3(0.85f, 0.9f, 0.92f), foam * 0.45f);
    h.reflectivity *= 1.0f - foam;
}

// Estado de un camino (un rayo que va rebotando). Lo comparten el camino escalar y los paquetes.
//
// "Ray cone" (Ray Tracing Gems, cap. 20): cada rayo representa en realidad un cono que
// cubre el píxel. coneWidth es su anchura actual y coneSpread cuánto se abre por unidad
// de distancia. Al llegar al suelo, la anchura dice qué trozo del tablero cubre el píxel.
struct PathState {
    Vec3 ro, rd;
    Vec3 result{0, 0, 0}, throughput{1, 1, 1};
    float coneWidth = 0.0f, coneSpread = 0.0f; // coneSpread = 0 desactiva el filtrado
    float travelled = 0.0f;                    // distancia recorrida desde la cámara (para el LOD del mar)
    bool alive = true;
};

// ¿Necesita este impacto un rayo de sombra? Sólo si la cara mira al sol.
static bool needsShadow(const Scene& scene, const Hit& h) { return dot(h.normal, scene.sunDir) > 0; }
// Punto de salida de los rayos de sombra y reflejados, separado un poco de la superficie
// para no volver a chocar con ella por errores de redondeo. Sobre el agua ondulada hace
// falta algo más de margen.
static Vec3 shadowOrigin(const Hit& h) { return h.pos + h.normal * (h.sphereIndex == -1 ? 0.01f : kEps); }

// Sombreado de UN rebote (tipo Whitted: luz directa con sombras duras + reflejo especular).
// Recibe el impacto y si está a la sombra; acumula el color y prepara el rayo reflejado.
static void shadeBounce(const Scene& scene, PathState& S, Hit& h, bool shadowed) {
    if (h.t == kInf) {
        S.result += S.throughput * sky(S.rd, scene.sunDir);
        S.alive = false;
        return;
    }
    S.coneWidth += S.coneSpread * h.t;
    S.travelled += h.t;
    // Esferas: textura procedural, filtrada con el ray cone (ver textures.h).
    const bool isSphere = h.sphereIndex >= 0 || h.sphereIndex == -2;
    const bool isTeapot = h.sphereIndex == -5;
    if (isSphere) tex::apply(h.texSeed, h.normal, h.normal, S.rd, S.coneWidth, h.radius, h.albedo, h.reflectivity);
    if (isTeapot) tex::apply(h.texSeed, h.uvDir, h.normal, S.rd, S.coneWidth, h.radius, h.albedo, h.reflectivity);
    if (h.sphereIndex == -1) {
        if (scene.ocean.amp > 0.0f) shadeWater(scene.ocean, h, S.rd, S.coneWidth);
        else h.albedo = floorAlbedo(h.pos, S.rd, S.coneWidth);
    }
    float ndl = std::max(0.0f, dot(h.normal, scene.sunDir));
    float shadow = (ndl > 0 && shadowed) ? 0.0f : 1.0f;
    Vec3 halfV = normalize(scene.sunDir - S.rd);
    float spec = shadow > 0 ? pow64(std::max(0.0f, dot(h.normal, halfV))) : 0.0f;
    Vec3 ambient = h.albedo * Vec3(0.18f, 0.2f, 0.25f);
    Vec3 direct = h.albedo * (ndl * shadow * 1.6f) + Vec3(1, 1, 1) * (spec * 0.6f);

    // Niebla: a partir de cierta distancia el color se funde con el del cielo. Oculta
    // dónde termina el mundo visible (gViewDist) y que no se vea el borde de golpe.
    float fog = std::clamp((h.t - 0.45f * gViewDist) / (0.55f * gViewDist), 0.0f, 1.0f);
    fog = fog * fog;
    S.result += S.throughput * ((ambient + direct) * ((1.0f - h.reflectivity) * (1.0f - fog)) +
                                sky(S.rd, scene.sunDir) * fog);
    S.throughput = S.throughput * (h.reflectivity * (1.0f - fog));
    if (h.reflectivity < 0.01f) {
        S.alive = false;
        return;
    }
    // Un espejo convexo abre el cono: a lo ancho de la huella la normal gira
    // coneWidth/radio radianes, y la dirección reflejada el doble.
    if (isSphere || isTeapot) S.coneSpread += 2.0f * S.coneWidth / h.radius;
    S.ro = shadowOrigin(h);
    S.rd = reflect(S.rd, h.normal);
}

// Camino escalar completo: un rayo y sus rebotes, de uno en uno.
// Si se pasa firstHit, se reutiliza como primer impacto (ya calculado por quien llama).
static Vec3 trace(const Scene& scene, Vec3 ro, Vec3 rd, float spread, const Hit* firstHit = nullptr) {
    PathState S;
    S.ro = ro;
    S.rd = rd;
    S.coneSpread = spread;
    for (int bounce = 0; bounce < kMaxBounces && S.alive; ++bounce) {
        Hit h;
        if (bounce == 0 && firstHit) h = *firstHit;
        else intersect(scene, S.ro, S.rd, h, S.travelled);
        bool shadowed = h.t < kInf && needsShadow(scene, h) && inShadow(scene, shadowOrigin(h), scene.sunDir);
        shadeBounce(scene, S, h, shadowed);
    }
    return S.result;
}

// Conversión lineal -> sRGB con una tabla precalculada: evita un pow por canal y píxel.
static float toSRGB(float c) {
    static constexpr int N = 8192;
    static const std::vector<float> lut = [] {
        std::vector<float> t(N + 1);
        for (int i = 0; i <= N; ++i) {
            float v = float(i) / N;
            t[i] = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
        }
        return t;
    }();
    // Red de seguridad: con un NaN, std::clamp devuelve NaN y int(NaN) sería un índice
    // absurdo (lectura fuera de la tabla = segfault). "!(c > 0)" es cierto también para NaN.
    if (!(c > 0.0f)) return 0.0f;
    if (c >= 1.0f) return lut[N];
    return lut[int(c * N + 0.5f)];
}

// ---------------------------------------------------------------- Fotograma

void FrameBuffers::resize(int w, int h) {
    width = w;
    height = h;
    color.assign(size_t(w) * h * 4, 0.0f);
    depth.assign(size_t(w) * h, 1.0f);
    motion.assign(size_t(w) * h * 2, 0.0f);
}

// Escribe en los buffers el color ya calculado, la profundidad y el motion vector del píxel.
static void writePixel(const RenderParams& P, FrameBuffers& out, int x, int y, const Vec3& rd, const Hit& primary,
                       Vec3 col) {
    const int w = out.width, h = out.height;
    const Camera& cam = P.camera;
    const size_t i = size_t(y) * w + x;
    // Tonemap sencillo (Reinhard) + sRGB: DLSS en modo LDR espera valores en [0,1].
    col = Vec3(col.x / (1 + col.x), col.y / (1 + col.y), col.z / (1 + col.z)) * 1.6f;
    out.color[i * 4 + 0] = toSRGB(col.x);
    out.color[i * 4 + 1] = toSRGB(col.y);
    out.color[i * 4 + 2] = toSRGB(col.z);
    out.color[i * 4 + 3] = 1.0f;

    // Profundidad y motion vectors, a partir del MISMO impacto primario (como hace un
    // rasterizador: la profundidad lleva jitter, los motion vectors no).
    // Motion vector = dónde estaba el punto en el fotograma anterior - dónde está ahora,
    // ambos proyectados sin jitter.
    float curX, curY, prevX, prevY;
    bool ok;
    if (primary.t < kInf) {
        out.depth[i] = cam.depth01(dot(primary.pos - cam.pos, cam.forward));
        Vec3 prevPos = primary.pos;
        if (primary.sphereIndex >= 0) { // el objeto se movió: deshacemos su desplazamiento
            const Vec3& cNow = P.scene.spheres[primary.sphereIndex].center;
            const Vec3& cPrev = P.prevScene.spheres[primary.sphereIndex].center;
            prevPos = primary.pos - (cNow - cPrev);
        } else if (primary.sphereIndex == -4 && P.prevScene.meshInst.mesh) {
            // Malla: el mismo punto del objeto, colocado con la posición y giro anteriores.
            prevPos = P.prevScene.meshInst.toWorld(P.scene.meshInst.toObject(primary.pos));
        } else if (primary.sphereIndex == -5) { // tetera del mundo: posición y giro anteriores
            GridSphere now, prev;
            if (gridSphereAt(primary.cellX, primary.cellZ, P.scene.ocean, now) &&
                gridSphereAt(primary.cellX, primary.cellZ, P.prevScene.ocean, prev) && now.teapot && prev.teapot)
                prevPos = prev.inst.toWorld(now.inst.toObject(primary.pos));
        } else if (primary.sphereIndex == -2) { // esfera flotante: ¿dónde estaba con la ola anterior?
            GridSphere now, prev;
            if (gridSphereAt(primary.cellX, primary.cellZ, P.scene.ocean, now) &&
                gridSphereAt(primary.cellX, primary.cellZ, P.prevScene.ocean, prev))
                prevPos = primary.pos - (now.center - prev.center);
        }
        ok = cam.project(primary.pos, w, h, curX, curY) && P.prevCamera.project(prevPos, w, h, prevX, prevY);
    } else {
        out.depth[i] = 1.0f;
        // El cielo está "en el infinito": sólo importa la rotación de la cámara.
        ok = cam.projectDir(rd, w, h, curX, curY) && P.prevCamera.projectDir(rd, w, h, prevX, prevY);
    }
    out.motion[i * 2 + 0] = ok ? prevX - curX : 0.0f;
    out.motion[i * 2 + 1] = ok ? prevY - curY : 0.0f;
}

// spread = ángulo que abarca un píxel (de render), escalado por footprintScale (ray cones).
static float pixelSpread(const RenderParams& P, int h) {
    return P.filterTextures ? 2.0f * P.camera.tanHalfFovY / float(h) * P.footprintScale : 0.0f;
}

// Rayo primario de un píxel. Con 1 muestra por píxel pasa por el centro + jitter: el jitter
// cambia en cada fotograma y así DLSS ve sub-píxeles distintos y reconstruye detalle.
static Vec3 primaryDir(const RenderParams& P, int x, int y, int w, int h) {
    return P.camera.rayDir(float(x) + 0.5f + P.jitterX, float(y) + 0.5f + P.jitterY, w, h);
}

// Un píxel, un rayo cada vez (camino escalar; también el de la imagen de referencia).
static void renderPixel(const RenderParams& P, FrameBuffers& out, int x, int y) {
    const int w = out.width, h = out.height;
    const Camera& cam = P.camera;
    Vec3 rd = primaryDir(P, x, y, w, h);
    Hit primary;
    intersect(P.scene, cam.pos, rd, primary);
    const float spread = pixelSpread(P, h);
    Vec3 col(0, 0, 0);
    int n = P.samplesPerPixel;
    if (n == 1) {
        col = trace(P.scene, cam.pos, rd, spread, &primary); // reutilizamos el impacto primario
    } else { // supermuestreo para la imagen de referencia
        for (int s = 0; s < n; ++s) {
            float jx = halton(s + 1, 2) - 0.5f, jy = halton(s + 1, 3) - 0.5f;
            col += trace(P.scene, cam.pos, cam.rayDir(float(x) + 0.5f + jx, float(y) + 0.5f + jy, w, h), spread);
        }
        col = col / float(n);
    }
    writePixel(P, out, x, y, rd, primary, col);
}

// ================================================================ Paquetes de rayos
//
// Hasta ahora el SIMD era "1 rayo contra 16 esferas". En el mundo infinito casi todo el
// tiempo se va en recorrer casillas (DDA), y eso iba rayo a rayo. Aquí se le da la vuelta:
// 16 rayos de un bloque de 4x4 píxeles viajan JUNTOS, cada uno en un carril SIMD.
//
// Cada rayo sigue su propio camino por la rejilla (su casilla ix, iz, su t...), pero todos
// avanzan un paso a la vez con las mismas instrucciones. Los que ya han terminado se
// desactivan con una máscara. Como los rayos de píxeles vecinos recorren casi las mismas
// casillas, casi nunca hay carriles esperando. Es el modelo de programación de las GPU
// (y de ISPC o Embree en CPU).

using simd::vfloat;
using simd::vint;
using simd::vmask;

struct RayPacket {
    vfloat ox, oy, oz, dx, dy, dz;
};

// cellHash() y rndFrom(), pero para W casillas a la vez.
static inline vint cellHashV(vint ix, vint iz) {
    using namespace simd;
    vint h = (ix * set1i(int32_t(0x8da6b343u))) ^ (iz * set1i(int32_t(0xd8163841u)));
    h = h ^ srl<16>(h);
    h = h * set1i(int32_t(0x7feb352du));
    h = h ^ srl<15>(h);
    h = h * set1i(int32_t(0x846ca68bu));
    return h ^ srl<16>(h);
}
static inline vfloat rndFromV(vint base, uint32_t seed) {
    using namespace simd;
    vint h = base + set1i(int32_t(seed * 0x9e3779b9u));
    h = h ^ srl<15>(h);
    h = h * set1i(int32_t(0x2c1b3c6du));
    h = h ^ srl<12>(h);
    return toFloat(srl<8>(h)) * set1(1.0f / 16777216.0f);
}

// gridSphereAt() para W casillas: qué carriles tienen esfera, y su centro y radio.
// teapot: carriles cuya casilla tiene tetera (entonces cx..r es su esfera envolvente).
static inline vmask gridSphereAtV(const Ocean& oc, vint ix, vint iz, vfloat& cx, vfloat& cy, vfloat& cz,
                                  vfloat& r, vmask& teapot) {
    using namespace simd;
    vfloat gx = (toFloat(ix) + set1(0.5f)) * set1(kCell), gz = (toFloat(iz) + set1(0.5f)) * set1(kCell);
    vint base = cellHashV(ix, iz);
    vmask present = ((gx * gx + gz * gz) >= set1(kPlazaRadius * kPlazaRadius)) & (rndFromV(base, 1) <= set1(0.45f));
    r = set1(0.3f) + set1(0.7f) * rndFromV(base, 2);
    vfloat room = set1(0.5f * kCell) - r;
    cx = gx + (rndFromV(base, 3) * set1(2.0f) - set1(1.0f)) * room;
    cz = gz + (rndFromV(base, 4) * set1(2.0f) - set1(1.0f)) * room;
    vmask floating = rndFromV(base, 5) < set1(0.2f);
    vfloat hover = select(floating, set1(0.5f) + set1(1.5f) * rndFromV(base, 6), set1(0.0f));
    cy = r + hover + ocean::height(cx, cz, oc);
    teapot = maskNone();
    if (gSceneMesh && gTeapotRatio > 0.0f) {
        teapot = present & (rndFromV(base, 9) < set1(gTeapotRatio));
        if (any(teapot)) { // mismas cuentas que gridSphereAt() para las teteras
            vfloat rxz = min(set1(0.45f) + set1(0.95f) * rndFromV(base, 2), set1(1.4f));
            vfloat troom = set1(0.5f * kCell) - rxz;
            vfloat tx = gx + (rndFromV(base, 3) * set1(2.0f) - set1(1.0f)) * troom;
            vfloat tz = gz + (rndFromV(base, 4) * set1(2.0f) - set1(1.0f)) * troom;
            vfloat scale = rxz * set1(1.0f / gMeshInfo.rxz);
            vfloat baseY = ocean::height(tx, tz, oc) - set1(0.15f * gMeshInfo.height * oc.amp) * scale + hover;
            cx = select(teapot, tx, cx);
            cz = select(teapot, tz, cz);
            cy = select(teapot, baseY + set1(gMeshInfo.boxCenter.y - gMeshInfo.pivot.y) * scale, cy);
            r = select(teapot, set1(gMeshInfo.boundRadius * 1.02f) * scale, r);
        }
    }
    return present;
}

// raySphere() para W rayos contra W esferas (una por carril).
static inline vmask raySphereV(const RayPacket& R, vfloat cx, vfloat cy, vfloat cz, vfloat r, vfloat& t) {
    using namespace simd;
    vfloat ocx = R.ox - cx, ocy = R.oy - cy, ocz = R.oz - cz;
    vfloat b = fmadd(ocx, R.dx, fmadd(ocy, R.dy, ocz * R.dz));
    vfloat px = ocx - R.dx * b, py = ocy - R.dy * b, pz = ocz - R.dz * b;
    vfloat disc = r * r - fmadd(px, px, fmadd(py, py, pz * pz));
    vmask hit = disc >= set1(0.0f);
    vfloat sq = sqrt(max(disc, set1(0.0f)));
    vfloat eps = set1(kEps);
    vfloat t0 = -b - sq, t1 = sq - b;
    t = select(t0 >= eps, t0, t1);
    return hit & (t >= eps);
}

struct GridHitV {
    vmask hit;
    vfloat t, cx, cy, cz, r;
    vint ix, iz;
    vmask teapot;       // carriles que han chocado con una tetera (y no con una esfera)
    vint tri;
    vfloat u, v;
};

// gridTrace() para un paquete: W recorridos DDA en paralelo.
static GridHitV gridTraceV(const Ocean& oc, const RayPacket& R, vfloat tMin, vfloat tMax, vmask active,
                           bool anyHit) {
    using namespace simd;
    const vfloat zero = set1(0.0f), inf = set1(kInf);
    GridHitV out{maskNone(), inf, zero, zero, zero, zero, set1i(0), set1i(0), maskNone(), set1i(0), zero, zero};

    // 1) Recortar cada rayo a la losa kGridBottom <= y <= kGridTop.
    vmask flat = abs(R.dy) < set1(1e-7f);
    vmask flatInside = flat & (R.oy >= set1(kGridBottom)) & (R.oy <= set1(kGridTop));
    vfloat safeDy = select(flat, set1(1.0f), R.dy);
    vfloat t0 = (set1(kGridBottom) - R.oy) / safeDy, t1 = (set1(kGridTop) - R.oy) / safeDy;
    vfloat lo = select(flat, set1(-kInf), min(t0, t1)), hi = select(flat, inf, max(t0, t1));
    active = active & (~flat | flatInside);
    tMin = max(tMin, lo);
    tMax = min(min(tMax, hi), set1(gViewDist));
    active = active & (tMin < tMax);
    if (!any(active)) return out;

    // 2) Casilla de partida y avance de t por casilla, por carril.
    vfloat px = fmadd(R.dx, tMin, R.ox), pz = fmadd(R.dz, tMin, R.oz);
    vfloat ixf = floor(px / set1(kCell)), izf = floor(pz / set1(kCell));
    vint ix = toInt(ixf), iz = toInt(izf);
    vmask posX = R.dx > zero, posZ = R.dz > zero;
    vint stepX = select(posX, set1i(1), set1i(-1)), stepZ = select(posZ, set1i(1), set1i(-1));
    vmask hasX = abs(R.dx) > set1(1e-9f), hasZ = abs(R.dz) > set1(1e-9f);
    vfloat sdx = select(hasX, R.dx, set1(1.0f)), sdz = select(hasZ, R.dz, set1(1.0f));
    vfloat dX = select(hasX, set1(kCell) / abs(sdx), inf), dZ = select(hasZ, set1(kCell) / abs(sdz), inf);
    vfloat nextX = select(hasX, tMin + ((ixf + select(posX, set1(1.0f), zero)) * set1(kCell) - px) / sdx, inf);
    vfloat nextZ = select(hasZ, tMin + ((izf + select(posZ, set1(1.0f), zero)) * set1(kCell) - pz) / sdz, inf);

    // 3) Todos los carriles avanzan a la vez; los que encuentran esfera se apagan.
    vfloat t = tMin;
    for (int steps = 0; steps < 1024 && any(active); ++steps) {
        vfloat cx, cy, cz, r, th;
        vmask isTeapot;
        vmask m = gridSphereAtV(oc, ix, iz, cx, cy, cz, r, isTeapot) & active;
        if (any(m)) {
            // Ojo: primero la llamada y DESPUÉS usar th. En "f(th) & (th < x)" C++ no garantiza
            // qué lado se evalúa antes, y th podría leerse sin haberse escrito.
            vmask h = raySphereV(R, cx, cy, cz, r, th);
            vmask teapotCand = h & m & isTeapot; // tocan la envolvente de una tetera
            h = h & m & ~isTeapot & (th < tMax);
            if (!anyHit) h = h & (th >= t - set1(1e-3f));
            // Teteras: los carriles que están en la MISMA casilla (casi siempre varios, porque
            // los rayos del bloque van juntos) recorren juntos el BVH de esa tetera.
            if (any(teapotCand)) {
                alignas(64) int32_t cix[W], ciz[W];
                store(cix, ix);
                store(ciz, iz);
                uint32_t pending = bits(teapotCand);
                while (pending) {
                    int l0 = __builtin_ctz(pending);
                    uint32_t group = 0;
                    for (uint32_t b = pending; b; b &= b - 1) {
                        int l = __builtin_ctz(b);
                        if (cix[l] == cix[l0] && ciz[l] == ciz[l0]) group |= 1u << l;
                    }
                    pending &= ~group;
                    GridSphere gs;
                    if (!gridSphereAt(cix[l0], ciz[l0], oc, gs) || !gs.teapot) continue;
                    const MeshInstance& mi = gs.inst;
                    const float c = std::cos(-mi.yaw), sn = std::sin(-mi.yaw), is = 1.0f / mi.scale;
                    vfloat px = R.ox - set1(mi.pos.x), py = R.oy - set1(mi.pos.y), pz = R.oz - set1(mi.pos.z);
                    vfloat O[3] = {set1(mi.pivot.x) + (set1(c) * px + set1(sn) * pz) * set1(is),
                                   set1(mi.pivot.y) + py * set1(is),
                                   set1(mi.pivot.z) + (set1(-sn) * px + set1(c) * pz) * set1(is)};
                    vfloat D[3] = {(set1(c) * R.dx + set1(sn) * R.dz) * set1(is), R.dy * set1(is),
                                   (set1(-sn) * R.dx + set1(c) * R.dz) * set1(is)};
                    vfloat tm = tMax, mu = set1(0.0f), mv = set1(0.0f);
                    vint mt = set1i(0);
                    vmask mh = mi.mesh->intersectPacket(O, D, maskFromBits(group), anyHit, tm, mt, mu, mv);
                    if (!anyHit) mh = mh & (tm >= t - set1(1e-3f));
                    if (!any(mh)) continue;
                    out.hit = out.hit | mh;
                    out.teapot = out.teapot | mh;
                    out.t = select(mh, tm, out.t);
                    out.tri = select(mh, mt, out.tri);
                    out.u = select(mh, mu, out.u);
                    out.v = select(mh, mv, out.v);
                    out.ix = select(mh, ix, out.ix);
                    out.iz = select(mh, iz, out.iz);
                    active = active & ~mh;
                }
            }
            if (any(h)) {
                out.hit = out.hit | h;
                out.t = select(h, th, out.t);
                out.cx = select(h, cx, out.cx);
                out.cy = select(h, cy, out.cy);
                out.cz = select(h, cz, out.cz);
                out.r = select(h, r, out.r);
                out.ix = select(h, ix, out.ix);
                out.iz = select(h, iz, out.iz);
                active = active & ~h;
            }
        }
        vmask mx = nextX < nextZ;
        t = select(mx, nextX, nextZ);
        nextX = select(mx, nextX + dX, nextX);
        nextZ = select(mx, nextZ, nextZ + dZ);
        ix = select(mx, ix + stepX, ix);
        iz = select(mx, iz, iz + stepZ);
        active = active & (t < tMax);
    }
    return out;
}

// Rayos de sombra de un paquete (cualquier impacto basta). Devuelve qué carriles están a la sombra.
static vmask shadowV(const Scene& scene, const RayPacket& R, vmask need) {
    using namespace simd;
    vmask shadowed = maskNone();
    vfloat tb;
    vmask nearPlaza = raySphereV(R, set1(scene.boundCenter.x), set1(scene.boundCenter.y), set1(scene.boundCenter.z),
                                 set1(scene.boundRadius), tb);
    nearPlaza = nearPlaza & need;
    for (size_t i = 0; any(nearPlaza) && i < scene.spheres.size(); ++i) {
        const Sphere& s = scene.spheres[i];
        vfloat t;
        shadowed = shadowed | (raySphereV(R, set1(s.center.x), set1(s.center.y), set1(s.center.z), set1(s.radius), t) & need);
    }
    const MeshInstance& mi = scene.meshInst;
    vmask rest = need & ~shadowed;
    if (mi.mesh && any(rest)) {
        vfloat tbm;
        vmask nearMesh = raySphereV(R, set1(mi.boundCenter.x), set1(mi.boundCenter.y), set1(mi.boundCenter.z),
                                    set1(mi.boundRadius), tbm);
        nearMesh = nearMesh & rest;
        if (any(nearMesh)) {
            const float c = std::cos(-mi.yaw), sn = std::sin(-mi.yaw), is = 1.0f / mi.scale;
            vfloat px = R.ox - set1(mi.pos.x), py = R.oy - set1(mi.pos.y), pz = R.oz - set1(mi.pos.z);
            vfloat O[3] = {set1(mi.pivot.x) + (set1(c) * px + set1(sn) * pz) * set1(is),
                           set1(mi.pivot.y) + py * set1(is),
                           set1(mi.pivot.z) + (set1(-sn) * px + set1(c) * pz) * set1(is)};
            vfloat D[3] = {(set1(c) * R.dx + set1(sn) * R.dz) * set1(is), R.dy * set1(is),
                           (set1(-sn) * R.dx + set1(c) * R.dz) * set1(is)};
            vfloat tm = set1(kInf), mu, mv;
            vint mt;
            shadowed = shadowed | mi.mesh->intersectPacket(O, D, nearMesh, true, tm, mt, mu, mv);
        }
    }
    rest = need & ~shadowed;
    if (any(rest)) shadowed = shadowed | gridTraceV(scene.ocean, R, set1(kEps), set1(kInf), rest, true).hit;
    return shadowed;
}

// intersectWater() para un paquete: los mismos pasos (cotas ±A, regula falsi, LOD), con
// máscaras en vez de ifs. Todos los carriles hacen las mismas iteraciones.
static vmask intersectWaterV(const Ocean& oc, const RayPacket& R, vmask active, vfloat tMax, vfloat travelled,
                             vfloat& tHit) {
    using namespace simd;
    vmask down = active & (R.dy < set1(-1e-6f));
    if (!any(down)) return down;
    vfloat dy = select(down, R.dy, set1(-1.0f));
    vfloat tFlat = (set1(0.0f) - R.oy) / dy;
    const float A = kWaveAmp * oc.amp;
    tHit = tFlat;
    vmask nearWaves = down & ((travelled + tFlat) <= set1(kWaterLodDist));
    if (A > 0.0f && any(nearWaves)) {
        auto gap = [&](vfloat t) {
            return fmadd(dy, t, R.oy) - ocean::height(fmadd(R.dx, t, R.ox), fmadd(R.dz, t, R.oz), oc);
        };
        vfloat tA = max((set1(A) - R.oy) / dy, set1(0.0f)), tB = (set1(-A) - R.oy) / dy;
        // Pasos seguros, todos los carriles a la vez (los que ya llegaron se quedan quietos).
        vfloat approach = set1(1.25f) * ((set1(0.0f) - dy) + set1(ocean::kMaxSlope * oc.amp) * sqrt(R.dx * R.dx + R.dz * R.dz));
        vfloat fA = gap(tA);
        vmask marching = nearWaves & (fA > set1(kWaterClose)) & (tA < tB);
        for (int i = 0; i < kWaterMarch && any(marching); ++i) {
            tA = select(marching, min(tA + fA / approach, tB), tA);
            fA = select(marching, gap(tA), fA);
            marching = marching & (fA > set1(kWaterClose)) & (tA < tB);
        }
        vmask arrived = fA <= set1(kWaterClose);
        const vfloat tArrived = tA; // la regula falsi de abajo modifica tA: guardamos este valor
        vfloat fB = gap(tB);
        vfloat t = tFlat;
        vfloat side = set1(0.0f); // +1 = se movió A, -1 = se movió B (Illinois)
        for (int i = 0; i < kWaterIters; ++i) {
            vfloat den = fA - fB;
            t = select(den > set1(1e-7f), tA + (tB - tA) * fA / select(den > set1(1e-7f), den, set1(1.0f)),
                       set1(0.5f) * (tA + tB));
            vfloat f = gap(t);
            vmask above = f > set1(0.0f), below = ~above;
            vmask halveB = above & (side > set1(0.5f)), halveA = below & (side < set1(-0.5f));
            tA = select(above, t, tA);
            fA = select(above, f, select(halveA, fA * set1(0.5f), fA));
            tB = select(above, tB, t);
            fB = select(below, f, select(halveB, fB * set1(0.5f), fB));
            side = select(above, set1(1.0f), set1(-1.0f));
        }
        t = select(arrived, tArrived, t);
        tHit = select(nearWaves, t, tFlat);
    }
    return down & (tHit > set1(kEps)) & (tHit < tMax);
}

// Impacto más cercano para un paquete de rayos (con orígenes y direcciones distintos por
// carril): plaza (esfera a esfera, W rayos cada vez), suelo y rejilla. Rellena un Hit por carril.
static void intersectPacket(const Scene& scene, const RayPacket& R, vmask active, vfloat travelled, const Vec3* ro,
                            const Vec3* rd,
                            Hit* hits) {
    using namespace simd;
    vfloat best = select(active, set1(kInf), set1(-1.0f)); // carriles inactivos: nada puede ganar
    vfloat kind = set1(-3.0f); // >=0 plaza, -1 suelo, -2 rejilla, -3 nada
    vfloat tb;
    vmask nearPlaza = raySphereV(R, set1(scene.boundCenter.x), set1(scene.boundCenter.y), set1(scene.boundCenter.z),
                                 set1(scene.boundRadius), tb);
    nearPlaza = nearPlaza & active;
    for (size_t i = 0; any(nearPlaza) && i < scene.spheres.size(); ++i) {
        const Sphere& s = scene.spheres[i];
        vfloat t;
        vmask m = raySphereV(R, set1(s.center.x), set1(s.center.y), set1(s.center.z), set1(s.radius), t);
        m = m & (t < best); // en una sentencia aparte: t ya está escrita
        best = select(m, t, best);
        kind = select(m, set1(float(i)), kind);
    }
    // La malla: rayos al espacio del objeto (todos con la misma transformación) y BVH en paquete.
    vint meshTri = set1i(0);
    vfloat meshU = set1(0.0f), meshV = set1(0.0f);
    const MeshInstance& mi = scene.meshInst;
    if (mi.mesh) {
        vfloat tbm;
        vmask nearMesh = raySphereV(R, set1(mi.boundCenter.x), set1(mi.boundCenter.y), set1(mi.boundCenter.z),
                                    set1(mi.boundRadius), tbm);
        nearMesh = nearMesh & active;
        if (any(nearMesh)) {
            const float c = std::cos(-mi.yaw), sn = std::sin(-mi.yaw), is = 1.0f / mi.scale;
            vfloat px = R.ox - set1(mi.pos.x), py = R.oy - set1(mi.pos.y), pz = R.oz - set1(mi.pos.z);
            vfloat O[3] = {set1(mi.pivot.x) + (set1(c) * px + set1(sn) * pz) * set1(is),
                           set1(mi.pivot.y) + py * set1(is),
                           set1(mi.pivot.z) + (set1(-sn) * px + set1(c) * pz) * set1(is)};
            vfloat D[3] = {(set1(c) * R.dx + set1(sn) * R.dz) * set1(is), R.dy * set1(is),
                           (set1(-sn) * R.dx + set1(c) * R.dz) * set1(is)};
            vfloat tm = best;
            vmask m = mi.mesh->intersectPacket(O, D, nearMesh, false, tm, meshTri, meshU, meshV);
            best = select(m, tm, best);
            kind = select(m, set1(-4.0f), kind);
        }
    }
    {
        vfloat t;
        vmask m = intersectWaterV(scene.ocean, R, active, best, travelled, t);
        m = m & (t < best);
        best = select(m, t, best);
        kind = select(m, set1(-1.0f), kind);
    }
    GridHitV g = gridTraceV(scene.ocean, R, set1(kEps), max(best, set1(0.0f)), active, false);
    {
        vmask m = g.hit & (g.t < best);
        best = select(m, g.t, best);
        kind = select(m, set1(-2.0f), kind);
    }

    alignas(64) float tArr[W], kindArr[W], gcx[W], gcy[W], gcz[W], gr[W];
    alignas(64) int32_t gix[W], giz[W], mtri[W], gtri[W];
    alignas(64) float gu[W], gv[W];
    store(gtri, g.tri); store(gu, g.u); store(gv, g.v);
    const uint32_t teapotBits = bits(g.teapot);
    alignas(64) float mu[W], mv[W];
    store(mtri, meshTri); store(mu, meshU); store(mv, meshV);
    store(tArr, best); store(kindArr, kind);
    store(gcx, g.cx); store(gcy, g.cy); store(gcz, g.cz); store(gr, g.r);
    store(gix, g.ix); store(giz, g.iz);
    uint32_t act = bits(active);
    for (int l = 0; l < W; ++l) {
        Hit& H = hits[l];
        H = Hit{};
        int k = int(kindArr[l]);
        if (!((act >> l) & 1u) || k == -3) continue; // inactivo o cielo
        H.t = tArr[l];
        H.pos = ro[l] + rd[l] * H.t;
        if (k >= 0) {
            const Sphere& s = scene.spheres[k];
            H.normal = normalize(H.pos - s.center);
            H.albedo = s.albedo;
            H.reflectivity = s.reflectivity;
            H.radius = s.radius;
            H.sphereIndex = k;
            H.center = s.center;
            H.texSeed = plazaTexSeed(k);
        } else if (k == -4) {
            H.normal = mi.normalToWorld(mi.mesh->normalAt(mtri[l], mu[l], mv[l]));
            H.albedo = mi.albedo;
            H.reflectivity = mi.reflectivity;
            H.sphereIndex = -4;
        } else if (k == -1) {
            H.normal = Vec3(0, 1, 0);
            H.reflectivity = 0.1f;
            H.sphereIndex = -1; // el color del tablero lo calcula shadeBounce() (filtrado)
        } else {
            GridSphere gs;
            if ((teapotBits >> l) & 1u) { // tetera: se reconstruye su instancia desde la casilla
                gridSphereAt(gix[l], giz[l], scene.ocean, gs);
                gridSphereMaterial(gix[l], giz[l], gs);
                H.normal = gs.inst.normalToWorld(gs.inst.mesh->normalAt(gtri[l], gu[l], gv[l]));
                H.uvDir = normalize(gs.inst.toObject(H.pos) - gMeshInfo.boxCenter);
                H.sphereIndex = -5;
            } else {
                gs.center = Vec3(gcx[l], gcy[l], gcz[l]);
                gs.radius = gr[l];
                gridSphereMaterial(gix[l], giz[l], gs);
                H.normal = normalize(H.pos - gs.center);
                H.sphereIndex = -2;
            }
            H.albedo = gs.albedo;
            H.reflectivity = gs.reflectivity;
            H.radius = gs.radius;
            H.center = gs.center;
            H.texSeed = cellHash(gix[l], giz[l]);
            H.cellX = gix[l];
            H.cellZ = giz[l];
        }
    }
}

// Un bloque de píxeles (4x4 con AVX-512, 4x2 con AVX2). TODOS los rebotes van en paquete:
// en cada rebote, los W rayos vivos se intersecan juntos, sus sombras se lanzan juntas, y
// sólo el sombreado (unas pocas operaciones) se hace carril a carril. Los reflejos en el
// suelo (un espejo plano) siguen siendo rayos casi paralelos: el paquete se mantiene coherente.
static void renderTile(const RenderParams& P, FrameBuffers& out, int x0, int y0, int tw) {
    using namespace simd;
    const int w = out.width, h = out.height;
    const Scene& scene = P.scene;
    const Camera& cam = P.camera;
    const float spread = pixelSpread(P, h);

    PathState paths[W];
    Vec3 primaryDirs[W];
    Hit primaryHits[W], hits[W];
    for (int l = 0; l < W; ++l) {
        // Los carriles fuera de la imagen repiten el último píxel válido (no se escriben).
        int px = std::min(x0 + l % tw, w - 1), py = std::min(y0 + l / tw, h - 1);
        primaryDirs[l] = primaryDir(P, px, py, w, h);
        paths[l].ro = cam.pos;
        paths[l].rd = primaryDirs[l];
        paths[l].coneSpread = spread;
    }

    for (int bounce = 0; bounce < kMaxBounces; ++bounce) {
        // 1) Paquete con los rayos que siguen vivos.
        alignas(64) float ox[W], oy[W], oz[W], dx[W], dy[W], dz[W], live[W], trav[W];
        Vec3 ro[W], rd[W];
        for (int l = 0; l < W; ++l) {
            ro[l] = paths[l].ro;
            rd[l] = paths[l].rd;
            ox[l] = ro[l].x; oy[l] = ro[l].y; oz[l] = ro[l].z;
            dx[l] = rd[l].x; dy[l] = rd[l].y; dz[l] = rd[l].z;
            live[l] = paths[l].alive ? 1.0f : 0.0f;
            trav[l] = paths[l].travelled;
        }
        vmask active = load(live) > set1(0.5f);
        if (!any(active)) break;
        RayPacket R{load(ox), load(oy), load(oz), load(dx), load(dy), load(dz)};

        // 2) Impactos.
        intersectPacket(scene, R, active, load(trav), ro, rd, hits);
        if (bounce == 0)
            for (int l = 0; l < W; ++l) primaryHits[l] = hits[l];

        // 3) Sombras de esos impactos, en paquete (misma dirección: el sol).
        alignas(64) float sox[W], soy[W], soz[W], need[W];
        for (int l = 0; l < W; ++l) {
            bool n = paths[l].alive && hits[l].t < kInf && needsShadow(scene, hits[l]);
            Vec3 o = n ? shadowOrigin(hits[l]) : Vec3(0, 0, 0);
            sox[l] = o.x; soy[l] = o.y; soz[l] = o.z;
            need[l] = n ? 1.0f : 0.0f;
        }
        RayPacket S{load(sox), load(soy), load(soz), set1(scene.sunDir.x), set1(scene.sunDir.y), set1(scene.sunDir.z)};
        uint32_t shadowBits = bits(shadowV(scene, S, load(need) > set1(0.5f)));

        // 4) Sombreado carril a carril y siguiente rayo.
        for (int l = 0; l < W; ++l)
            if (paths[l].alive) shadeBounce(scene, paths[l], hits[l], (shadowBits >> l) & 1u);
    }

    // 5) Escribir los píxeles del bloque que caen dentro de la imagen.
    for (int l = 0; l < W; ++l) {
        int x = x0 + l % tw, y = y0 + l / tw;
        if (x >= w || y >= h) continue;
        writePixel(P, out, x, y, primaryDirs[l], primaryHits[l], paths[l].result);
    }
}

void renderFrame(const RenderParams& params, FrameBuffers& out) {
    if (params.usePackets && simd::W > 1 && params.samplesPerPixel == 1) {
        // Bloques de 4 x (W/4) píxeles: 4x4 con AVX-512, 4x2 con AVX2.
        const int tw = 4, th = simd::W / 4;
        const int tilesX = (out.width + tw - 1) / tw, tilesY = (out.height + th - 1) / th;
        #pragma omp parallel for schedule(dynamic, 1)
        for (int ty = 0; ty < tilesY; ++ty)
            for (int tx = 0; tx < tilesX; ++tx) renderTile(params, out, tx * tw, ty * th, tw);
        return;
    }
    // Un rayo cada vez. OpenMP reparte las filas entre los hilos; schedule(dynamic): cada
    // hilo coge la siguiente fila libre, porque unas filas cuestan mucho más que otras.
    #pragma omp parallel for schedule(dynamic, 1)
    for (int y = 0; y < out.height; ++y)
        for (int x = 0; x < out.width; ++x) renderPixel(params, out, x, y);
}

int simdWidth() { return simd::W; }

void countGridObjects(const Vec3& c, float radius, long& spheres, long& teapots) {
    spheres = teapots = 0;
    int i0 = int(std::floor((c.x - radius) / kCell)), i1 = int(std::floor((c.x + radius) / kCell));
    int k0 = int(std::floor((c.z - radius) / kCell)), k1 = int(std::floor((c.z + radius) / kCell));
    Ocean oc;
    for (int iz = k0; iz <= k1; ++iz)
        for (int ix = i0; ix <= i1; ++ix) {
            float dx = (float(ix) + 0.5f) * kCell - c.x, dz = (float(iz) + 0.5f) * kCell - c.z;
            if (dx * dx + dz * dz > radius * radius) continue;
            GridSphere g;
            if (gridSphereAt(ix, iz, oc, g)) (g.teapot ? teapots : spheres)++;
        }
}

bool gridObjectAt(int ix, int iz, const Ocean& oc, GridObject& o) {
    GridSphere g;
    if (!gridSphereAt(ix, iz, oc, g)) return false;
    gridSphereMaterial(ix, iz, g);
    o.teapot = g.teapot;
    o.center = g.center;
    o.radius = g.radius;
    o.inst = g.inst;
    o.albedo = g.albedo;
    o.reflectivity = g.reflectivity;
    o.texSeed = cellHash(ix, iz);
    o.ix = ix;
    o.iz = iz;
    return true;
}

void collectGridObjects(const Vec3& c, float radius, const Ocean& oc, std::vector<GridObject>& out) {
    out.clear();
    int i0 = int(std::floor((c.x - radius) / kCell)), i1 = int(std::floor((c.x + radius) / kCell));
    int k0 = int(std::floor((c.z - radius) / kCell)), k1 = int(std::floor((c.z + radius) / kCell));
    for (int iz = k0; iz <= k1; ++iz)
        for (int ix = i0; ix <= i1; ++ix) {
            float dx = (float(ix) + 0.5f) * kCell - c.x, dz = (float(iz) + 0.5f) * kCell - c.z;
            if (dx * dx + dz * dz > radius * radius) continue;
            GridObject o;
            if (gridObjectAt(ix, iz, oc, o)) out.push_back(o);
        }
}
