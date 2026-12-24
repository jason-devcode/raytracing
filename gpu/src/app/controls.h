// Controles del panel que se repiten.
#pragma once
#include "imgui.h"

// Un deslizador que vuelve a su valor de fábrica con doble clic.
inline bool slider(const char* label, float* v, float lo, float hi, float base, const char* format = "%.2f") {
    bool changed = ImGui::SliderFloat(label, v, lo, hi, format, ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
        *v = base;
        changed = true;
    }
    ImGui::SetItemTooltip("Doble clic: volver a %.4g", double(base));
    return changed;
}
