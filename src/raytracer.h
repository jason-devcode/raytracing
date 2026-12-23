// Raytracer por CPU. Esta es la parte "didáctica": todo se calcula a mano.
//
// Además del color, produce lo que DLSS necesita para reconstruir la imagen:
//   - profundidad del primer impacto (0 = plano cercano, 1 = lejano/cielo)
//   - motion vectors: dónde estaba cada píxel en el fotograma anterior
#pragma once
#include "math.h"
#include "ocean.h"
#include "mesh.h"
#include <vector>

struct Camera {
    Vec3 pos, forward, right, up;
    float tanHalfFovY = 0.5f, aspect = 16.0f / 9.0f;
    float nearZ = 0.1f, farZ = 200.0f;

    static Camera lookAt(Vec3 pos, Vec3 target, float fovYDeg, float aspect);

    // Dirección del rayo que pasa por la posición (sx, sy) en píxeles.
    // (0,0) es la esquina superior izquierda; el centro del píxel (x,y) es (x+0.5, y+0.5).
    Vec3 rayDir(float sx, float sy, int w, int h) const;

    // Proyecta un punto del mundo a coordenadas de píxel (sin jitter).
    // Devuelve false si el punto está detrás de la cámara.
    bool project(const Vec3& p, int w, int h, float& px, float& py) const;

    // Igual, pero para una dirección (un punto "en el infinito", p. ej. el cielo).
    bool projectDir(const Vec3& d, int w, int h, float& px, float& py) const;

    // Profundidad estilo rasterizador (0..1, no lineal) a partir de la distancia en el eje de la cámara.
    float depth01(float viewZ) const;
};

struct Sphere {
    Vec3 center;
    float radius;
    Vec3 albedo;
    float reflectivity; // 0 = mate, 1 = espejo
};

// Una "foto" de la escena en un instante concreto.
// Una malla colocada en el mundo: posición, escala uniforme y giro alrededor del eje Y.
// Los rayos se pasan al espacio del objeto (en vez de mover los triángulos), así el BVH
// se construye una sola vez aunque la tetera se mueva.
struct MeshInstance {
    const Mesh* mesh = nullptr;
    Vec3 pos;           // dónde queda el "pivote" en el mundo
    Vec3 pivot;         // punto del objeto que se coloca en pos (centro de la base)
    float scale = 1.0f;
    float yaw = 0.0f;
    Vec3 albedo{0.62f, 0.6f, 0.57f}; // porcelana: no del todo blanca, para que se lea el volumen
    float reflectivity = 0.3f;
    Vec3 boundCenter;   // esfera envolvente en el mundo
    float boundRadius = 0.0f;

    static Vec3 rotY(const Vec3& v, float a) {
        float c = std::cos(a), s = std::sin(a);
        return {c * v.x + s * v.z, v.y, -s * v.x + c * v.z};
    }
    Vec3 toWorld(const Vec3& p) const { return pos + rotY((p - pivot) * scale, yaw); }
    Vec3 toObject(const Vec3& p) const { return pivot + rotY(p - pos, -yaw) * (1.0f / scale); }
    Vec3 dirToObject(const Vec3& d) const { return rotY(d, -yaw) * (1.0f / scale); }
    Vec3 normalToWorld(const Vec3& n) const { return rotY(n, yaw); }
};

// Malla que se pondrá en la plaza (nullptr = ninguna). La pone main() al cargar el .obj.
// La misma malla se reparte por el mundo infinito (ver setGridTeapots).
void setSceneMesh(const Mesh* mesh);

// Proporción de casillas ocupadas del mundo infinito que tienen tetera en vez de esfera
// (0 = ninguna, 1 = todas). Todas comparten el mismo BVH: es "instanciación".
void setGridTeapots(float ratio);
float gridTeapots();

// Distancia de visión (más allá, niebla). Por defecto 80.
void setViewDistance(float d);
float viewDistance();

// Objeto de una casilla del mundo infinito, tal como lo ve el raytracer (para la versión
// GPU, que construye con ellos las instancias del TLAS).
struct GridObject {
    bool teapot = false;
    Vec3 center;          // esfera: centro; tetera: centro de su esfera envolvente
    float radius = 0;     // esfera: radio; tetera: radio de la envolvente
    MeshInstance inst;    // tetera: colocación (posición, giro, escala)
    Vec3 albedo;
    float reflectivity = 0;
    uint32_t texSeed = 0;
    int ix = 0, iz = 0;
};
// ¿Hay objeto en la casilla (ix, iz) con las olas `oc`? Mismo resultado que en la CPU.
bool gridObjectAt(int ix, int iz, const Ocean& oc, GridObject& out);
// Todos los objetos de las casillas a menos de `radius` de `c`.
void collectGridObjects(const Vec3& c, float radius, const Ocean& oc, std::vector<GridObject>& out);

// Cuenta los objetos del mundo infinito a menos de `radius` de `c` (para el contador).
void countGridObjects(const Vec3& c, float radius, long& spheres, long& teapots);

struct Scene {
    std::vector<Sphere> spheres;
    Vec3 sunDir;  // dirección HACIA el sol (normalizada)
    Ocean ocean;  // el mar (tiempo y amplitud de las olas); amp = 0: suelo de tablero
    MeshInstance meshInst; // la tetera (u otro .obj), si hay

    // Las mismas esferas en formato "SoA" (structure of arrays): todas las X juntas,
    // todas las Y juntas... Así una instrucción SIMD carga 8 o 16 esferas de golpe.
    // Se rellenan hasta múltiplo de 16 con esferas "imposibles" (radio² negativo).
    std::vector<float> cx, cy, cz, r2;
    // Esfera que envuelve a todas las anteriores: si un rayo no la toca, no hace falta
    // probar ninguna de ellas (la idea básica de un BVH, con un solo nivel).
    Vec3 boundCenter;
    float boundRadius = 0;
    void pack();

    // sea = false: suelo de tablero plano, como antes.
    static Scene at(float timeSeconds, bool sea = true);
};

// Buffers que produce el raytracer en cada fotograma, todos a resolución de render.
struct FrameBuffers {
    int width = 0, height = 0;
    std::vector<float> color;  // RGBA, sRGB ya tonemapeado, [0,1]
    std::vector<float> depth;  // 1 float por píxel, [0,1]
    std::vector<float> motion; // 2 floats por píxel, en píxeles: posAnterior - posActual
    void resize(int w, int h);
};

struct RenderParams {
    Camera camera, prevCamera;
    Scene scene, prevScene;
    float jitterX = 0, jitterY = 0; // desplazamiento sub-píxel en [-0.5, 0.5]
    int samplesPerPixel = 1;        // >1 sólo para la imagen de referencia

    // Filtrado de texturas (el tablero del suelo) según la huella del píxel: el equivalente
    // en raytracing al filtrado anisotrópico de una GPU.
    bool filterTextures = true;
    // Tamaño de la huella respecto a un píxel de render. Con DLSS conviene filtrar al tamaño
    // del píxel de SALIDA (render/salida, p. ej. 0.5), como el "mip bias" negativo que pide NVIDIA.
    float footprintScale = 1.0f;

    // Trazar los rayos primarios (y sus sombras) en paquetes de W rayos con SIMD.
    // false = un rayo cada vez (para comparar).
    bool usePackets = true;
};

// Carriles SIMD con los que se compiló el raytracer (1, 8 o 16).
int simdWidth();

// Renderiza en paralelo usando todos los hilos de la CPU.
void renderFrame(const RenderParams& params, FrameBuffers& out);

// Cámara que orbita alrededor de la escena.
Camera orbitCamera(float timeSeconds, float aspect);
