// Lo que se puede retocar en vivo desde el panel (ui.h): la luz y el acabado de la imagen. Los valores de
// fábrica no cambian nada.
#pragma once
#include "math.h"

// La ciudad (city_layout.h): cambiar cualquiera de los cinco primeros la vuelve a generar.
struct CityLook {
    int seed = 1986;
    float vegetation = 1.0f, furniture = 1.0f; // cuánta hay, frente a lo normal
    float parked = 0.68f;                      // plazas de aparcamiento ocupadas
    float height = 1.0f;                       // lo altos que son los centros
    float reach = 1500.0f;                     // hasta dónde se ven edificios, en metros
    float traffic = 1.0f;
    float wet = 0.10f;                         // asfalto mojado
    bool sameCity(const CityLook& o) const {
        return seed == o.seed && vegetation == o.vegetation && furniture == o.furniture && parked == o.parked && height == o.height;
    }
};

// El plano de pruebas (scenario_plane.cpp): asfalto de foto, calculado donde da el rayo, o las dos cosas.
struct PlaneLook {
    enum Mode { Photo, Procedural, Mixed, Split }; // Split: los tres, de izquierda a derecha
    int mode = Procedural;
    int seed = 7;
    float wear = 0.55f;   // lo gastado: áridos a la vista y pulidos
    float cracks = 0.45f;
    float dirt = 0.45f;   // polvo en lo hondo y manchas
    float relief = 1.0f;
    bool tiles = false;   // en la mezcla, pintar el mosaico con que se reparte la foto (rt/aperiodic.glsl)
};

struct Look {
    CityLook city;
    PlaneLook plane;
    float clouds = 1.0f; // cuántas nubes: 1 las de siempre, 0 casi ninguna
    // Imagen (bloom.comp, al final de todo)
    float exposure = 0.0f; // en diafragmas: +1 es el doble de luz
    float contrast = 1.0f, saturation = 1.0f;
    float warmth = 0.0f;   // -1 frío, +1 cálido
    float glow = 1.0f, vignette = 0.0f, grain = 0.0f;
    // La cámara (camera_pass.h). En la ciudad va siempre; en los demás escenarios, si se activa.
    bool camera = false;
    float autoExposure = 1.0f, localLight = 1.0f, sunRays = 1.0f, sharpness = 0.55f;
    int curve = 0;         // 0 la del escenario, 1 ACES, 2 Blender Filmic
    // El reloj: con él, el sol, la luna y el cielo son los de esa hora (atmosphere.h).
    bool clock = false;
    float hour = 17.0f;
    float inRoom = 1.0f;   // 1 dentro de una habitación, 0 al aire libre (lo pone la aplicación)
    // Luz
    bool ownSun = false;   // usar el sol de abajo en vez del del escenario
    float sunAzimuth = 0.0f, sunHeight = 30.0f; // en grados
    float sun = 1.0f, lamps = 1.0f, bounce = 1.0f; // cuánto multiplican a los del escenario
};
