// El panel de atajos, con el estado actual de cada opción (el overlay sólo lo redibuja si
// cambia el texto).
#include "app.h"

#include <cstdio>

void App::updateHud() {
    const Settings& s = cfg;
    if (!s.helpOpen) {
        overlay.setContent("H · atajos    F1 · controles", {});
        return;
    }
    char res[32], tp[16], vd[16];
    std::snprintf(res, sizeof res, "%ux%u", outW, outH);
    std::snprintf(tp, sizeof tp, "%.0f %%", gridTeapots() * 100.0f);
    std::snprintf(vd, sizeof vd, "%.0f", viewDistance());
    overlay.setContent("Atajos  (H para plegar)",
                       {{"W A S D", "moverse (Shift corre)", ""},
                        {"Q / E", "bajar / subir", ""},
                        {"Flechas, ratón", "mirar", ""},
                        {"Rueda del ratón", "zoom", ""},
                        {"Espacio", "suavizado", aaName(s.aa)},
                        {"1 … 5", "calidad DLSS", dlssModeName(s.dlssMode)},
                        {"L", "red de DLSS", dlssPresetName(s.preset)},
                        {"− / +", "resolución", res},
                        {"Tab", "escenario", s.scenario == 5 ? "ciudad" : s.scenario == 4 ? "estudio" : s.scenario == 3 ? "pabellón" : s.scenario == 2 ? "interior" : s.scenario == 1 ? "valle" : "mar"},
                        {"C", "que corra el reloj", s.look.clock ? (s.clockRuns ? "sí" : "parado") : "sin reloj"},
                        {"N", "día / noche", s.look.clock ? (isDark() ? "noche" : "día") : s.night ? "noche" : s.scenario == 3 ? "atardecer" : "día"},
                        {"G", "iluminación global (rebote)", s.gi ? "sí" : "no"},
                        {"O", "oclusión ambiental (sin G)", s.ao ? "sí" : "no"},
                        {"B", "mapas de normales del coche", s.normalMaps ? "sí" : "no"},
                        {"F", "farolillos en el mar", s.lanternsOn ? std::to_string(s.lanternCount) : "no"},
                        {"R", "sombras de las luces", s.restir ? "ReSTIR (1 rayo)" : "exactas (1 por luz)"},
                        {"M", "mar / tablero", s.sea ? "mar" : "tablero"},
                        {"T", "teteras", tp},
                        {"V", "visión", vd},
                        {"F1", "panel de controles", s.panelOpen ? "sí" : "no"},
                        {"P", "pausa", s.paused ? "sí" : ""},
                        {"Esc", "salir", ""}});
}
