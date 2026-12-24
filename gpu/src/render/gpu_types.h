// Estructuras que comparten la CPU y el shader de rayos (shaders/rt/bindings.glsl): mismo
// formato byte a byte (std430 / std140). Si se cambia algo aquí, cambiarlo también allí.
#pragma once
#include "math.h"

#include <cstdint>

inline constexpr uint32_t kMaxObjects = 1u << 18;
inline constexpr int kMaxLights = 1024;
inline constexpr int kMaterialFloats = 36; // "struct Material" del shader: 9 vec4
inline constexpr uint32_t kMaxTextures = 1024; // tamaño de textures[] en el shader
inline constexpr int kMaxEmitters = 256;

// Tipo de objeto (Obj.info.x).
enum ObjKind : uint32_t { kKindSphere = 0, kKindMesh = 1, kKindBox = 2, kKindBulb = 3 };
// Material (Obj.info.z): cómo lo sombrea el shader.
enum ObjMaterial : uint32_t {
    kMatPlain = 0,      // color liso
    kMatProcedural = 1, // textura procedural de las esferas (textures.glsl)
    kMatMosaic = 2,     // mosaico de la plataforma
    kMatMesh = 3,       // materiales de la malla (.mtl / glTF)
    kMatCrystal = 4,    // cuarzo que refracta, o burbuja de jabón si es una esfera
    kMatGrass = 5,      // briznas de pasto
    kMatDroplet = 6,    // gota maciza de vidrio de color (albedo = absorción σ)
    kMatLeaf = 7,       // árboles y arbustos (foliage.h)
    kMatFlame = 8,      // llama: una esfera que se recorre como un volumen
    kMatPane = 9,       // vidrio de ventana: lámina fina (albedo = su tinte)
};

// "struct Obj" del shader (std430).
struct ObjGPU {
    float albedoRefl[4];
    uint32_t info[4]; // x = tipo, y = semilla de textura, z = material, w = primer triángulo (mallas)
    float prev[3][4]; // transformación objeto->mundo del fotograma anterior
    float extra[4];   // x = radio envolvente (ray cone y filtrado de texturas), yzw = centro de la malla
};
static_assert(sizeof(ObjGPU) == 96, "ObjGPU debe coincidir con el shader");

// "struct Triangle" del shader: lo que se necesita al chocar con uno, todo junto.
struct TriangleGPU {
    uint32_t normal[3], tangent[3]; // empaquetadas (unpackDirection en el shader)
    float uv[3][2];
    int32_t material;
    float lodBase;
};
static_assert(sizeof(TriangleGPU) == 56, "TriangleGPU debe coincidir con el shader");

// "struct Light" del shader.
struct LightGPU {
    float pos[4];   // xyz, w = radio de la bombilla
    float color[4]; // rgb = color x intensidad, w = alcance
};

// "struct Emitter" del shader: una luz de área con forma de cilindro (ver rt/interior.glsl).
struct EmitterGPU {
    float a[4];     // un extremo del eje, w = radio
    float b[4];     // el otro, w = 0 tubo (con malla), 1 panel que sólo emite hacia dir, 2 bombilla sin malla, 3 panel que no se ve en los reflejos
    float color[4]; // rgb = radiancia, w = 2 · radio · largo · luminancia
    float dir[4];   // w = (largo / 2)^2
};

// El uniform "Frame" del shader (std140: todo vec4).
struct FrameUBO {
    float camPos[4], camFwd[4], camRight[4], camUp[4]; // camRight.w = escenario, camUp.w = GI
    float prevPos[4], prevFwd[4], prevRight[4], prevUp[4]; // prevRight.w = atardecer
    float sunTime[4];    // xyz = sol o luna, w = tiempo
    float p0[4];         // jitter, ángulo del ray cone, distancia de la bruma
    float p1[4];         // amplitud de las olas, near, far, AO
    int32_t size[4];     // ancho, alto, muestras por píxel, número de fotograma
    float sunColor[4];   // rgb = luz del sol o de la luna, w = noche
    int32_t lightInfo[4]; // número de luces, mapas de normales, ReSTIR, historia válida
    float skyInfo[4];    // x = cuánto de la textura de cielo nueva (frente a la anterior); y = nº de emisores (interiores);
                         // z, w = antigüedad de las dos texturas de cielo (s de viento)
    float ambient[4];    // interiores: lo que aportan los rebotes que no se trazan; w = radio del sol
    float roomLo[4], roomHi[4]; // la habitación; roomLo.w = lámparas encendidas, roomHi.w = 1 si fuera hay cielo
    float airSun[4];     // xyz = dónde está el sol de verdad (aunque sea de noche), w = 1 si el cielo es el de atmosphere.h
    float airMoon[4];    // xyz = la luna, w = cuánto han girado las estrellas (radianes)
    float airSunColor[4]; // el color del disco del sol; w = por cuánto se multiplica el cielo en este escenario
    float airAmbient[4]; // la media del cielo
    float windowTint[4]; // la luz de las ventanas frente a la de la hora con que se hizo la escena
    float cloudNow[4], cloudBefore[4]; // lo que ha cambiado la luz desde que se hornearon las dos texturas de nubes
};

inline void put(float* dst, const Vec3& v, float w) {
    dst[0] = v.x;
    dst[1] = v.y;
    dst[2] = v.z;
    dst[3] = w;
}

// Una bombilla sin malla: una luz de área del tamaño de una esfera de radio r.
inline EmitterGPU bulbEmitter(const Vec3& p, float r, const Vec3& radiance) {
    EmitterGPU e;
    const Vec3 half(0.7853982f * r, 0, 0);
    put(e.a, p - half, r);
    put(e.b, p + half, 2.0f);
    put(e.color, radiance, 2.0f * r * (2.0f * half.x) * dot(radiance, Vec3(0.2126f, 0.7152f, 0.0722f)));
    put(e.dir, Vec3(0, 0, 0), half.x * half.x);
    return e;
}
