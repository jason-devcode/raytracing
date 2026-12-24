// Lo que la aplicación le pasa al renderizador en cada fotograma, y las luces puntuales que
// pone cada escenario.
#pragma once
#include "look.h"
#include "raytracer.h" // Camera, Scene: el mismo mundo que la versión CPU

struct FrameInput {
    Camera camera, prevCamera;
    Scene scene, prevScene;
    float jitterX = 0, jitterY = 0;
    float footprint = 1.0f; // huella del ray cone respecto al píxel de render
    float viewDist = 80.0f;
    int samplesPerPixel = 1;      // 1, o 4 para el supermuestreo (SSAA x4)
    bool night = true;            // noche: luna, estrellas y poca luz ambiente
    bool platform = true;         // plataforma en el centro (sustituye a la plaza de esferas)
    int scenario = 0;             // 0 = el mar con la plataforma de mosaico, 1 = el valle de pasto, 2 = el interior, 3 = el pabellón
    bool ambientOcclusion = true; // oclusión ambiental trazada (RTAO)
    bool normalMaps = true;       // mapas de normales de las mallas (el coche)
    bool restir = true;           // ReSTIR: un solo rayo de sombra por píxel para las luces puntuales
    bool gi = true;               // iluminación global (un rebote difuso) en vez de ambiente + AO
    bool resetHistory = false;    // la imagen anterior no vale (cambio de modo, de escena...)
    int lanterns = 0;             // farolillos flotando en el mar alrededor de la plataforma
    Look look;                    // retoques del panel
    int frameIndex = 0;           // para que los rayos al azar cambien en cada fotograma
};

// Luz puntual (farolas, farolillos, orbes): se ve como una bombilla y hace sombras.
struct PointLight {
    Vec3 pos;
    float bulbRadius;
    Vec3 color;          // color x intensidad
    float range;         // más allá no ilumina (y no se gasta su rayo de sombra)
    bool indoor = false; // lámpara de interior: encendida también de día
    Vec3 dir{0, 0, 0};   // un faro: sólo alumbra hacia ahí (la ciudad)
};
