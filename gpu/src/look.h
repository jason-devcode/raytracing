// Lo que se puede retocar en vivo desde el panel (ui.h): la luz y el acabado de la imagen. Los valores de
// fábrica no cambian nada.
#pragma once
#include "math.h"

struct Look {
    // Imagen (bloom.comp, al final de todo)
    float exposure = 0.0f; // en diafragmas: +1 es el doble de luz
    float contrast = 1.0f, saturation = 1.0f;
    float warmth = 0.0f;   // -1 frío, +1 cálido
    float glow = 1.0f, vignette = 0.0f;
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
