// El panel de controles (F1): escenario, luz, imagen, materiales y rendimiento. Todo lo que hacen las
// teclas y además lo que sólo tiene sentido con deslizadores.
#include "app.h"
#include "image_io.h"
#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>

namespace {
const char* kScenarioNames[kScenarioCount] = {"El mar", "El valle", "El garaje", "El pabellón", "El estudio", "La ciudad"};

// Un deslizador que vuelve a su valor de fábrica con doble clic.
bool slider(const char* label, float* v, float lo, float hi, float base, const char* format = "%.2f") {
    bool changed = ImGui::SliderFloat(label, v, lo, hi, format, ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
        *v = base;
        changed = true;
    }
    ImGui::SetItemTooltip("Doble clic: volver a %.4g", double(base));
    return changed;
}

bool matches(const std::string& name, const char* filter) {
    std::string a = name, b = filter;
    for (std::string* s : {&a, &b})
        for (char& c : *s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return a.find(b) != std::string::npos;
}
} // namespace

void App::buildPanel(bool& reset) {
    if (!cfg.panelOpen) return;
    Settings& s = cfg;
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - 16, 16), ImGuiCond_FirstUseEver, ImVec2(1, 0));
    ImGui::SetNextWindowSize(ImVec2(400, 640), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Controles  (F1)", &s.panelOpen)) {
        ImGui::End();
        return;
    }
    ImGui::PushItemWidth(-150);

    if (ImGui::CollapsingHeader("Escenario", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::BeginCombo("Lugar", kScenarioNames[s.scenario])) {
            for (int i = 0; i < kScenarioCount; ++i) {
                const bool there = scenarioAvailable(i);
                if (ImGui::Selectable(kScenarioNames[i], i == s.scenario, there ? 0 : ImGuiSelectableFlags_Disabled)) pendingScenario = i;
                if (!there && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Falta su modelo (ver el README)");
            }
            ImGui::EndCombo();
        }
        ImGui::BeginDisabled(s.scenario == 2 || s.scenario >= 4 || s.look.clock);
        reset |= ImGui::Checkbox("Noche", &s.night);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::Checkbox("Pausa", &s.paused);
        if (s.scenario == 0) {
            reset |= ImGui::Checkbox("Mar", &s.sea);
            ImGui::SameLine();
            reset |= ImGui::Checkbox("Farolillos", &s.lanternsOn);
            if (s.lanternsOn) ImGui::SliderInt("Cuántos", &s.lanternCount, 0, 1000);
        }
        slider("Velocidad", &fly.speed, 0.5f, s.scenario == 5 ? 80.0f : 20.0f, 6.0f, "%.1f m/s");
        slider("Zoom", &fly.fov, 8.0f, 90.0f, 50.0f, "%.0f grados");
        if (ImGui::Button("Volver al punto de partida")) pendingScenario = s.scenario;
    }

    if (s.scenario == 5 && ImGui::CollapsingHeader("Ciudad", ImGuiTreeNodeFlags_DefaultOpen)) {
        CityLook& c = s.look.city;
        const CityLook made;
        // Lo que obliga a generarla de nuevo se aplica al soltar, no a cada paso del deslizador.
        static CityLook draft;
        static bool editing = false;
        if (!editing) draft = c;
        bool done = false, active = false;
        const auto part = [&](bool) {
            active |= ImGui::IsItemActive();
            done |= ImGui::IsItemDeactivatedAfterEdit();
        };
        part(ImGui::InputInt("Semilla", &draft.seed));
        ImGui::SetItemTooltip("Cada número es otra ciudad: calles, edificios y todo lo que hay en ellas");
        if (ImGui::Button("Otra ciudad")) {
            draft.seed = int(hashU(uint32_t(draft.seed) + 1u) % 100000u);
            done = true;
        }
        part(ImGui::SliderFloat("Vegetación", &draft.vegetation, 0.0f, 2.5f, "x %.2f"));
        part(ImGui::SliderFloat("Mobiliario", &draft.furniture, 0.0f, 2.5f, "x %.2f"));
        part(ImGui::SliderFloat("Aparcados", &draft.parked, 0.0f, 1.0f, "%.2f"));
        part(ImGui::SliderFloat("Altura del centro", &draft.height, 0.0f, 2.0f, "x %.2f"));
        if (done) {
            const CityLook live = c;
            c = draft;
            c.reach = live.reach;
            c.traffic = live.traffic;
            c.wet = live.wet;
            reset = true;
        }
        editing = active;
        slider("Tráfico", &c.traffic, 0.0f, 3.0f, made.traffic, "x %.2f");
        slider("Suelo mojado", &c.wet, 0.0f, 1.0f, made.wet);
        slider("Alcance", &c.reach, 400.0f, 3000.0f, made.reach, "%.0f m");
        ImGui::Text("%zu objetos en escena", renderer.lastInstanceCount());
    }

    if (s.scenario != 2 && ImGui::CollapsingHeader("Hora del día", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Checkbox("Reloj", &s.look.clock);
        ImGui::SetItemTooltip("Sol, luna, cielo y luces según la hora. Sin él, la luz fija del escenario");
        ImGui::BeginDisabled(!s.look.clock);
        ImGui::SameLine();
        ImGui::Checkbox("En marcha  (C)", &s.clockRuns);
        char now[16];
        std::snprintf(now, sizeof now, "%02d:%02d", int(s.look.hour), int(s.look.hour * 60) % 60);
        if (ImGui::SliderFloat("Hora", &s.look.hour, 0.0f, 23.99f, now)) hourTarget = -1;
        ImGui::SliderFloat("Un día dura", &s.dayMinutes, 0.5f, 60.0f, "%.1f min", ImGuiSliderFlags_Logarithmic);
        const struct { const char* name; float hour; } moments[] = {{"Amanecer", 6.9f}, {"Mediodía", 13.0f}, {"Tarde", 17.0f}, {"Ocaso", 19.2f}, {"Noche", 22.5f}};
        for (const auto& m : moments) {
            if (&m != moments) ImGui::SameLine(0, 5);
            if (ImGui::SmallButton(m.name)) hourTarget = m.hour;
        }
        ImGui::EndDisabled();
    }

    if (ImGui::CollapsingHeader("Luz", ImGuiTreeNodeFlags_DefaultOpen)) {
        Look& l = s.look;
        ImGui::BeginDisabled(l.clock); // lo pone la hora
        if (ImGui::Checkbox("Mover el sol", &l.ownSun) && l.ownSun) { // desde donde está ahora
            const Vec3 d = renderer.currentSun();
            l.sunAzimuth = std::atan2(d.z, d.x) * 57.29578f;
            l.sunHeight = std::clamp(std::asin(std::clamp(d.y, -1.0f, 1.0f)) * 57.29578f, 2.0f, 89.0f);
        }
        ImGui::BeginDisabled(!l.ownSun);
        slider("Rumbo", &l.sunAzimuth, -180.0f, 180.0f, 0.0f, "%.0f grados");
        slider("Altura", &l.sunHeight, 2.0f, 89.0f, 30.0f, "%.0f grados");
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        slider("Nubes", &l.clouds, 0.0f, 1.0f, 1.0f, "x %.2f");
        slider("Sol", &l.sun, 0.0f, 4.0f, 1.0f, "x %.2f");
        slider("Lámparas y ventanas", &l.lamps, 0.0f, 4.0f, 1.0f, "x %.2f");
        slider("Luz de relleno", &l.bounce, 0.0f, 4.0f, 1.0f, "x %.2f");
        reset |= ImGui::Checkbox("Iluminación global", &s.gi);
        ImGui::SameLine();
        reset |= ImGui::Checkbox("ReSTIR", &s.restir);
    }

    if (ImGui::CollapsingHeader("Imagen", ImGuiTreeNodeFlags_DefaultOpen)) {
        Look& l = s.look;
        slider("Exposición", &l.exposure, -4.0f, 4.0f, 0.0f, "%+.2f EV");
        slider("Contraste", &l.contrast, 0.5f, 1.6f, 1.0f);
        slider("Saturación", &l.saturation, 0.0f, 2.0f, 1.0f);
        slider("Temperatura", &l.warmth, -1.0f, 1.0f, 0.0f, "%+.2f");
        if (s.scenario != 5) ImGui::Checkbox("Cámara HDR", &l.camera);
        if (s.scenario == 5 || l.camera) {
            slider("Exposición automática", &l.autoExposure, 0.0f, 1.5f, 1.0f, "x %.2f");
            slider("Luces y sombras", &l.localLight, 0.0f, 2.0f, 1.0f, "x %.2f");
            slider("Rayos de sol", &l.sunRays, 0.0f, 3.0f, 1.0f, "x %.2f");
            slider("Nitidez", &l.sharpness, 0.0f, 1.5f, 0.55f, "%.2f");
        }
        slider("Grano", &l.grain, 0.0f, 3.0f, 0.0f, "x %.2f");
        slider("Resplandor", &l.glow, 0.0f, 4.0f, 1.0f, "x %.2f");
        slider("Viñeta", &l.vignette, 0.0f, 1.0f, 0.0f);
        ImGui::Combo("Curva de color", &l.curve, "La del escenario\0ACES (cine)\0Filmic de Blender\0AgX (natural)\0Película de Florida\0");
        if (ImGui::Button("Luz e imagen de fábrica")) {
            const bool clock = l.clock;
            const float hour = l.hour;
            const CityLook city = l.city;
            l = Look{};
            l.city = city;
            l.clock = clock;
            l.hour = hour;
        }
    }

    if (ImGui::CollapsingHeader("Calidad")) {
        int aa = int(s.aa), mode = int(s.dlssMode), preset = int(s.preset);
        bool redo = ImGui::Combo("Suavizado", &aa, "DLSS\0Nativo\0Nativo + TAA\0Nativo + SSAA x4\0");
        ImGui::BeginDisabled(s.aa != AaMode::Dlss);
        redo |= ImGui::Combo("Calidad DLSS", &mode, "Ultra rendimiento\0Rendimiento\0Equilibrado\0Calidad\0DLAA\0");
        const bool net = ImGui::Combo("Red de DLSS", &preset, "K\0M\0E\0");
        ImGui::EndDisabled();
        redo |= ImGui::Combo("Resolución", &s.outIndex, "1080p\000900p\000720p\000540p\000360p\0");
        if (net) {
            s.preset = DlssPreset(preset);
            dlss.setPreset(s.preset);
        }
        if (redo || net) {
            s.aa = AaMode(aa);
            s.dlssMode = DlssMode(mode);
            pendingResize = true; // después de este fotograma: aún se está usando
        }
        ImGui::Checkbox("Mapas de normales", &s.normalMaps);
        ImGui::SameLine();
        ImGui::Checkbox("Oclusión (sin GI)", &s.ao);
    }

    if (ImGui::CollapsingHeader("Materiales")) {
        MeshLibrary& lib = renderer.meshes();
        ImGui::InputTextWithHint("Buscar", "madera, suelo...", materialFilter, sizeof materialFilter);
        if (ImGui::BeginListBox("##lista", ImVec2(-1, 150))) {
            for (int i = 0; i < lib.materialCount(); ++i)
                if (matches(lib.materialName(i), materialFilter) &&
                    ImGui::Selectable((lib.materialName(i) + "##" + std::to_string(i)).c_str(), i == material))
                    material = i;
            ImGui::EndListBox();
        }
        if (material >= 0 && material < lib.materialCount()) {
            float* m = lib.materialData(material); // ver "struct Material" del shader
            bool changed = ImGui::ColorEdit3(m[3] >= 0 ? "Tinte" : "Color", m, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
            if (s.scenario == 2 || s.scenario >= 4) {
                changed |= ImGui::SliderFloat(m[30] >= 0 ? "Rugosidad (x textura)" : "Rugosidad", m + 28, 0.0f, m[30] >= 0 ? 2.0f : 1.0f);
                changed |= ImGui::SliderFloat("Metal", m + 29, 0.0f, 1.0f);
                changed |= ImGui::SliderFloat("Brillo", m + 34, 0.0f, 3.0f);
            } else {
                changed |= ImGui::SliderFloat("Reflejo", m + 4, 0.0f, 1.0f);
            }
            if (m[5] >= 0) changed |= ImGui::SliderFloat("Relieve", m + 6, 0.0f, 3.0f);
            changed |= ImGui::DragFloat3("Luz propia", m + 8, 0.05f, 0.0f, 200.0f, "%.2f");
            if (changed) lib.materialsChanged();
        }
    }

    if (ImGui::CollapsingHeader("Rendimiento")) {
        ImGui::Text("%.0f fps   ·   %.1f ms de tarjeta", double(shownFps), double(renderer.gpuTlasMs() + renderer.gpuRaysMs() + renderer.gpuPostMs()));
        ImGui::Text("Rayos %.2f · suavizado %.2f · objetos %.2f ms", double(renderer.gpuRaysMs()), double(renderer.gpuPostMs()), double(renderer.gpuTlasMs()));
        ImGui::PlotLines("##ms", frameMs, IM_ARRAYSIZE(frameMs), frameMsAt, "ms por fotograma", 0.0f, 33.0f, ImVec2(-1, 60));
        ImGui::Text("Render a %u x %u, en pantalla %u x %u", renderer.width(), renderer.height(), outW, outH);
        ImGui::Text("%.1f GB libres en la tarjeta", double(vk.freeVideoMemory()) / 1e9);
    }
    ImGui::Spacing();
    if (ImGui::Button("Guardar una foto")) pendingShot = true;
    if (!shotMessage.empty()) {
        ImGui::SameLine();
        ImGui::TextWrapped("%s", shotMessage.c_str());
    }
    ImGui::PopItemWidth();
    ImGui::End();
}

// Lo que el panel pide y no se puede hacer a mitad de un fotograma.
void App::applyPending(bool& reset) {
    if (pendingShot) {
        pendingShot = false;
        const char* home = std::getenv("HOME");
        std::filesystem::path dir = std::filesystem::path(home ? home : ".") / "Imágenes";
        if (!std::filesystem::exists(dir)) dir = home ? home : ".";
        char name[64];
        const std::time_t now = std::time(nullptr);
        std::strftime(name, sizeof name, "raytracer_%Y%m%d_%H%M%S.png", std::localtime(&now));
        const std::string path = (dir / name).string();
        shotMessage = saveImagePng(vk, bloom.output(), path) ? path : "No se pudo guardar";
    }
    if (pendingResize) {
        pendingResize = false;
        outH = uint32_t(kOutHeights[cfg.outIndex]);
        outW = (uint32_t(float(outH) * aspect) + 1) & ~1u;
        reconfigure();
        reset = true;
    }
    if (pendingScenario >= 0) {
        const int n = pendingScenario;
        pendingScenario = -1;
        material = -1;
        enterScenario(n);
        fly.speed = 6.0f;
        reset = true;
    }
}
