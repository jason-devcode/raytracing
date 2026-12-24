// Raytracer por GPU (versión 2): todo el render en la GPU con los RT cores, y DLSS sobre
// las imágenes que deja el shader, sin pasar nunca por la CPU.
//
// Teclas (las mismas que la versión CPU, salvo Espacio):
//   W A S D  moverse (Shift = correr)   Q / E  bajar / subir
//   flechas / ratón (arrastrar)  mirar
//   Espacio  modo de suavizado: DLSS / nativo (sin suavizar) / nativo + TAA / nativo + SSAA x4
//   1..5     modo DLSS: Ultra Perf, Perf, Balanced, Quality, DLAA
//   - / +    resolución de salida (1080p, 900p, 720p, 540p, 360p)
//   T        teteras en el mundo infinito: 0 % / 50 % / 100 %
//   V        distancia de visión: 80 / 160 / 320
//   C        que corra el reloj (sol, luna y cielo de cada hora)
//   N        día / noche          Tab  escenario (mar / valle)
//   G        iluminación global   R    ReSTIR   F  farolillos   L  red de DLSS   B  mapas de normales
//   O        oclusión ambiental (RTAO) sí / no
//   F1       panel de controles (luz, imagen, materiales...)
//   H        desplegar / plegar el panel de atajos
//   M  mar / tablero   P  pausa   Esc  salir
//
// El código está repartido por carpetas (ver README, "Arquitectura del motor GPU"): app, edit, scenes, city, render, assets y gpu.
// Cada una sólo usa las de debajo. El shader de rayos, por módulos, en shaders/rt/.
#include "app.h"

int main(int argc, char** argv) {
    App app;
    if (!app.init(argc, argv)) return 1;
    const int code = app.run();
    app.destroy();
    return code;
}
