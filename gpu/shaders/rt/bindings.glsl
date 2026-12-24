// Recursos del shader: bindings del descriptor set, structs compartidas con C++
// (renderer.h / frame.h) y constantes globales.
// Parte de raytrace.comp (se incluye en este orden; ver la lista allí).

layout(set = 0, binding = 0) uniform accelerationStructureEXT tlas;
layout(set = 0, binding = 1, rgba16f) uniform writeonly image2D outColor;
layout(set = 0, binding = 2, r32f) uniform writeonly image2D outDepth;
layout(set = 0, binding = 3, rg16f) uniform writeonly image2D outMotion;

// Datos de cada instancia (el índice es el "custom index" de la instancia en el TLAS).
struct Obj {
    vec4 albedoRefl;  // rgb + reflectividad
    uvec4 info;       // x = tipo (0 esfera, 1 malla, 2 caja, 3 bombilla emisiva), y = semilla de textura,
                      // z = material (0 liso, 1 textura procedural, 2 mosaico, 3 materiales del .mtl),
                      // w = primer triángulo de su malla en los arrays de abajo
    vec4 prev0, prev1, prev2; // transformación objeto->mundo del fotograma ANTERIOR (filas 3x4)
    vec4 extra;       // x = radio envolvente; yzw = centro de la malla (espacio del objeto)
};
layout(std430, set = 0, binding = 4) readonly buffer Objs { Obj objs[]; };
// Las mallas (tetera, coche), todas seguidas: normal y UV de cada esquina de triángulo, y
// por triángulo su material y la base de su nivel de mip. El triángulo k de una instancia
// es el info.w + k de estos arrays (k = el índice de primitiva que da el hardware).
layout(std430, set = 0, binding = 6) readonly buffer CornerNormals { uint cornerNormals[]; };
// Las direcciones van empaquetadas en 32 bits: la esfera proyectada sobre un octaedro y desplegada en un
// cuadrado (Cigolle et al. 2014). El error es de centésimas de grado, y ocupan cuatro veces menos.
vec3 unpackDirection(uint v) {
    vec2 e = vec2(float(v & 0xFFFFu), float(v >> 17)) * vec2(2.0 / 65535.0, 2.0 / 32767.0) - 1.0;
    vec3 n = vec3(e, 1.0 - abs(e.x) - abs(e.y));
    float t = max(-n.z, 0.0);
    n.xy += mix(vec2(t), vec2(-t), greaterThanEqual(n.xy, vec2(0.0)));
    return normalize(n);
}
float unpackSign(uint v) { return (v & 0x10000u) != 0u ? -1.0 : 1.0; } // el bit 16: el signo de la bitangente
layout(std430, set = 0, binding = 7) readonly buffer CornerUVs { vec2 cornerUVs[]; };
struct TriInfo {
    int material;  // -1 = sin material
    float lodBase; // 0.5·log2(área en UV / área en el objeto)
};
layout(std430, set = 0, binding = 8) readonly buffer TriInfos { TriInfo triInfo[]; };
struct Material {
    vec4 kdLayer; // rgb = color difuso (Kd), w = su número en textures[] (-1 = sin textura)
    vec4 params;  // x = reflectividad, y = número del mapa de normales (-1 = no tiene), z = su intensidad,
                  // w = barniz (1: los reflejos usan la normal sin el mapa)
    vec4 emission; // rgb = luz que emite (faros, pilotos), w = cristal (1: la luz lo atraviesa)
    vec4 baseU, baseV;     // UV de la textura de color: u' = dot(baseU.xyz, (u, v, 1)), v' igual
    vec4 normalU, normalV; // UV del mapa de normales (cada textura se repite a su manera)
    // Sólo en las escenas de interior (rt/interior.glsl):
    vec4 pbr;   // x = rugosidad, y = metal, z = textura de los dos (G, B) o -1, w = de emisión o -1
    vec4 flags; // x = es un emisor de la lista de luces, y = 1 recortado por alfa, +2 si es una hoja (la luz la atraviesa), z = brillo (1 = el 4 % normal), w = calcomanía
};
layout(std430, set = 0, binding = 9) readonly buffer Materials { Material materials[]; };
layout(set = 0, binding = 10) uniform sampler2D textures[1024]; // kMaxTextures: color (sRGB) y datos
// Tangente (xyz) y signo de la bitangente (w) de cada esquina: la base del mapa de normales.
layout(std430, set = 0, binding = 11) readonly buffer CornerTangents { uint cornerTangents[]; };
// ReSTIR: el reservorio de cada píxel. a = (luz elegida, W, M, -), b = (normal, distancia a la
// cámara) del punto, para saber si el reservorio de un píxel vecino sirve aquí. Se lee el del
// fotograma anterior y se escribe el de este.
//
// gi: la luz indirecta acumulada en este punto (rgb) y cuántos fotogramas resume (w), para la
// iluminación global (ver indirectLight); usa la misma normal y distancia (b) para reproyectar.
struct Reservoir {
    vec4 a;
    vec4 b;
    vec4 gi;
};
layout(std430, set = 0, binding = 13) readonly buffer PrevReservoirs { Reservoir prevRes[]; };
layout(std430, set = 0, binding = 14) writeonly buffer CurReservoirs { Reservoir curRes[]; };

layout(std140, set = 0, binding = 5) uniform Frame {
    vec4 camPos;    // w = tan(fov/2)
    vec4 camFwd;    // w = aspecto
    vec4 camRight;
    vec4 camUp;
    vec4 prevPos;   // cámara del fotograma anterior (para los motion vectors)
    vec4 prevFwd;
    vec4 prevRight; // w = atardecer (0/1)
    vec4 prevUp;
    vec4 sunTime;   // xyz = dirección hacia el sol, w = tiempo
    vec4 p0;        // x, y = jitter; z = ángulo del ray cone por píxel; w = distancia de visión
    vec4 p1;        // x = amplitud del mar (0 = tablero), y = near, z = far, w = oclusión ambiental (0/1)
    ivec4 size;     // x, y = resolución de render, z = rayos por píxel, w = número de fotograma
    vec4 sunColor;  // rgb = luz del sol (de día) o de la luna (de noche); w = noche (0..1)
    ivec4 lightInfo;      // x = número de luces puntuales, y = mapas de normales (0/1),
                          // z = ReSTIR (0/1), w = hay reservorios del fotograma anterior (0/1)
    vec4 skyInfo;         // x = cuánto de la textura de cielo actual frente a la anterior;
                          // y = número de emisores (interiores);
                          // z, w = segundos de viento desde que se horneó cada una
    vec4 ambient;         // interiores: lo que aportan los rebotes que no se trazan; fuera, por cuánto se
                          // multiplica la luz ambiente (el panel). w = radio aparente del sol
    vec4 roomLo, roomHi;  // la habitación de un interior con jardín; roomLo.w = 1 si las lámparas están
                          // encendidas, roomHi.w = 1 si fuera hay cielo
    vec4 airSun;          // dónde está el sol de verdad, también de noche; w = 1: cielo calculado (atmosphere.h)
    vec4 airMoon;         // la luna; w = giro de las estrellas
    vec4 airSunColor;     // el color del disco del sol; w = escala del cielo en este escenario
    vec4 airAmbient;      // la media del cielo
    vec4 windowTint;      // la luz de las ventanas frente a la de la hora con que se hizo la escena
    vec4 cloudNow, cloudBefore; // lo que ha cambiado la luz desde que se horneó cada textura de nubes
} F;

// Luces puntuales (farolas, farolillos): hasta 1024.
struct Light {
    vec4 pos;   // xyz = posición, w = radio de la bombilla
    vec4 color; // rgb = color x intensidad, w = alcance
};
layout(std430, set = 0, binding = 15) readonly buffer Lights { Light lights[]; };
// Rejilla de luces (la rellena la CPU en cada fotograma): el plano xz de -40 a 40 en celdas de
// 4x4; para cada celda (inicio, cantidad) de su lista de luces, y después las listas. Un punto
// sólo mira las luces de su celda.
layout(std430, set = 0, binding = 16) readonly buffer LightGrid { uint lightGrid[]; };
// El cielo con nubes volumétricas, horneado por clouds.comp (rgb = luz de las nubes, a = cuánto
// cielo de detrás se ve): la textura actual y la anterior, que se funden mientras se hornea la
// siguiente.
layout(set = 0, binding = 17) uniform sampler2D skyNow;
layout(set = 0, binding = 18) uniform sampler2D skyBefore;
layout(set = 0, binding = 22) uniform sampler2DArray oceanSlopes; // oleaje fino del mar (ocean_waves.comp)
layout(set = 0, binding = 23) uniform sampler2DArray oceanHeights;
layout(set = 0, binding = 20) uniform sampler2D distNow; // a cuántos metros están las nubes de skyNow
layout(set = 0, binding = 21) uniform sampler2D distBefore;
layout(set = 0, binding = 24) uniform sampler2D airTable; // el cielo sin nubes de esta hora (atmosphere.h)
layout(set = 0, binding = 19) uniform sampler2D seaSky; // lo que refleja el mar lejano, por rumbos (sea_sky.comp)
const int kGridN = 20;
const float kGridCell = 4.0, kGridOrigin = -40.0;
void lightCell(vec3 p, out uint first, out uint count) {
    ivec2 c = ivec2(floor((p.xz - kGridOrigin) / kGridCell));
    first = 0u;
    count = 0u;
    if (any(lessThan(c, ivec2(0))) || any(greaterThanEqual(c, ivec2(kGridN)))) return; // ninguna luz llega
    uint idx = uint(c.y * kGridN + c.x);
    first = lightGrid[2u * idx];
    count = lightGrid[2u * idx + 1u];
}

// Máscaras de instancia: las bombillas (0x02) se ven y se reflejan, pero no hacen sombra
// (si no, cada bombilla taparía su propia luz). El cristal (0x04) tampoco: la luz lo atraviesa.
const uint kMaskSolid = 0x01u;

// La luz ambiente que llega del cielo: azulada de día, casi nada de noche y malva al atardecer.
vec3 ambientLight() {
    if (F.airSun.w > 0.5) return F.airAmbient.rgb * F.ambient.rgb;
    vec3 day = mix(vec3(0.17, 0.22, 0.32), vec3(0.34, 0.295, 0.34), F.prevRight.w);
    return mix(day, vec3(0.03, 0.035, 0.06), F.sunColor.w) * F.ambient.rgb;
}

const int kMaxBounces = 3;
