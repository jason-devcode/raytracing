// El uniform "Frame" del shader: la cámara, el sol, el cielo y los ajustes de un fotograma. Es parte de GpuRenderer.
#include "renderer.h"
#include "descriptors.h"

#include <algorithm>
#include <cmath>
#include <cstring>

// Con qué luz se ve este fotograma.
struct GpuRenderer::Light {
    bool clock;    // la hora manda: sol, luna y cielo salen de atmosphere.h
    bool night;    // sin reloj y al aire libre: hay luna y no sol
    bool sunset;   // sin reloj: el sol, bajo y naranja
    bool interior; // un escenario con habitación (o la ciudad): su sol es el de SceneLights
    Vec3 sunDir, moonDir, sunLight;
};

namespace {
const Vec3 kNightGlow(0.030f, 0.036f, 0.055f); // lo que dan de noche las estrellas y el propio aire
constexpr float kRadians = 0.01745329f;
} // namespace

// El cielo de la hora: se recalcula cuando el sol se ha movido una décima de grado.
void GpuRenderer::updateAir(VkCommandBuffer cmd, Slot& s, float hour, bool& jump) {
    const Vec3 sun = Atmosphere::sunAt(hour);
    const bool first = airHour < 0;
    const float moved = first ? 9.0f : length(sun - air.sunDir);
    if (moved > 0.0015f) {
        atmosphere.compute(sun, Atmosphere::moonAt(hour), air);
        ++airVersion;
    }
    jump = moved > 0.12f; // siete grados de golpe: no es el reloj, es que lo han cambiado
    airHour = hour;
    if (s.airVersion == airVersion) return;
    s.airVersion = airVersion;
    std::memcpy(s.airData.mapped, air.sky.data(), air.sky.size() * sizeof(float));
    VkContext::imageBarrier(cmd, s.air.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy r{};
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    r.imageExtent = {Atmosphere::kWidth, Atmosphere::kHeight, 1};
    vkCmdCopyBufferToImage(cmd, s.airData.buffer, s.air.image, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    VkContext::imageBarrier(cmd, s.air.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
}

void GpuRenderer::fillFrameUniform(VkCommandBuffer cmd, const FrameInput& in, Slot& s) {
    const ScenarioInfo& info = in.scenario->info();
    const SceneLights* room = in.scenario->room();
    const Look& look = in.look;

    Light light;
    light.interior = room != nullptr;
    light.clock = look.clock && info.sky;
    light.night = in.night && !light.interior && !light.clock;
    // En el estudio atardece si el sol está bajo.
    const bool lowSun = light.interior && info.sky && (look.ownSun ? look.sunHeight < 9.0f : room->sunDir.y < 0.15f);
    light.sunset = (info.sunset || lowSun) && !light.night && !light.clock;
    const float az = look.sunAzimuth * kRadians, el = look.sunHeight * kRadians;
    const Vec3 own(std::cos(el) * std::cos(az), std::sin(el), std::cos(el) * std::sin(az));
    // De noche la luz direccional es la luna: más débil, azulada y desde otro sitio.
    light.moonDir = look.ownSun ? own : normalize(Vec3(-0.8f, 0.35f, 0.3f));
    // El sol a ~59° de altura, desde el sureste: la sombra de cada techo cae casi entera debajo de él (como a mediodía), y el interior
    // de la caseta, abierta al norte, queda a la sombra. Al atardecer, a unos 8° del horizonte y por detrás del edificio.
    light.sunDir = look.ownSun ? own : light.interior ? room->sunDir : light.sunset ? normalize(kSunsetDir) : normalize(Vec3(0.45f, 1.2f, 0.55f));
    light.sunLight = light.sunset ? Vec3(1.0f, 0.50f, 0.18f) * 4.2f : Vec3(1.0f, 0.93f, 0.82f) * 2.0f;

    // Las lámparas de noche, y el globo de cristal que se enciende con ellas.
    lampsOn = light.interior && light.clock && in.night;
    const int glass = lampsOn && !room->nightGlass.empty() ? meshLib.findMaterial(room->nightGlass) : -1;
    if (glass != litGlass) {
        for (const auto [which, e] : {std::pair{litGlass, 0.0f}, std::pair{glass, 7.0f}}) {
            if (which < 0 || which >= meshLib.materialCount()) continue;
            float* m = meshLib.materialData(which);
            m[8] = e;
            m[9] = 0.70f * e;
            m[10] = 0.40f * e;
        }
        litGlass = glass;
        meshLib.materialsChanged();
    }

    FrameUBO u{};
    const Camera &c = in.camera, &p = in.prevCamera;
    put(u.camPos, c.pos, c.tanHalfFovY);
    put(u.camFwd, c.forward, c.aspect);
    put(u.camRight, c.right, float(info.shader)); // w = qué suelo pone el shader
    put(u.camUp, c.up, in.gi ? 1.0f : 0.0f); // w = iluminación global
    put(u.prevPos, p.pos, p.tanHalfFovY);
    put(u.prevFwd, p.forward, p.aspect);
    put(u.prevRight, p.right, light.sunset ? 1.0f : 0.0f); // w = atardecer
    put(u.prevUp, p.up, 0);
    const float time = in.scene.ocean.time;
    put(u.sunTime, light.night ? light.moonDir : light.sunDir, time);
    // Sol algo cálido (la luz directa del sol es más amarilla que la del cielo, que es azul) y
    // luna tenue y fría.
    put(u.sunColor, (light.night ? Vec3(0.10f, 0.12f, 0.20f) : light.sunLight) * look.sun, light.night ? 1.0f : 0.0f);
    put(u.ambient, Vec3(look.bounce, look.bounce, look.bounce), 0);
    u.skyInfo[1] = float(s.emitters);

    bool jump = false;
    if (light.clock) updateAir(cmd, s, look.hour, jump);
    if (info.sky) updateSky(cmd, in, s, light, jump, u); // en el garaje no se ve: no se hornea
    if (info.ocean && in.scene.ocean.amp > 0.0f) ocean.update(cmd, time);
    if (light.interior) roomUniform(in, s, light, u);
    if (light.clock) clockUniform(in, light, u);
    else {
        put(u.airSunColor, Vec3(1, 1, 1), light.interior && info.sky ? 5.0f : 1.0f);
        put(u.windowTint, Vec3(1, 1, 1), 0);
    }
    u.roomLo[3] = lampsOn ? 1.0f : 0.0f;
    if (!light.interior) in.scenario->shaderParams(look, u.roomLo, u.roomHi);

    u.lightInfo[0] = int32_t(std::min<size_t>(lights.size(), kMaxLights));
    u.p0[0] = in.jitterX;
    u.p0[1] = in.jitterY;
    u.p0[2] = 2.0f * c.tanHalfFovY / float(renderH) * in.footprint; // ángulo del ray cone por píxel
    u.p0[3] = info.fog > 0 ? info.fog : in.viewDist; // distancia de la bruma
    u.p1[0] = in.scene.ocean.amp;
    u.p1[1] = c.nearZ;
    u.p1[2] = c.farZ;
    u.p1[3] = in.ambientOcclusion ? 1.0f : 0.0f;
    u.size[0] = int32_t(renderW);
    u.size[1] = int32_t(renderH);
    u.size[2] = in.samplesPerPixel;
    u.size[3] = in.frameIndex;
    u.lightInfo[1] = in.normalMaps ? 1 : 0;
    // ReSTIR sólo con 1 rayo por píxel (el supermuestreo x4 se queda exacto, de referencia), y
    // la historia sólo si el fotograma anterior se hizo igual.
    const bool restir = in.restir && in.samplesPerPixel == 1;
    if (in.resetHistory) historyFrames = 0;
    u.lightInfo[2] = restir ? 1 : 0;
    u.lightInfo[3] = historyFrames > 0 ? 1 : 0;
    ++historyFrames;
    shownSun = Vec3(u.sunTime[0], u.sunTime[1], u.sunTime[2]);
    std::memcpy(s.ubo.mapped, &u, sizeof u);
}

// El horneado de las nubes, y las dos texturas de cielo que funde el raytracer (cambian al terminar cada horneado).
void GpuRenderer::updateSky(VkCommandBuffer cmd, const FrameInput& in, Slot& s, const Light& light, bool jump, FrameUBO& u) {
    const Look& look = in.look;
    const float clear = 1.0f - std::min(look.clouds, 1.0f) * in.scenario->info().clouds, time = in.scene.ocean.time;
    const bool changed = std::fabs(clear - sky.clear) > 0.02f;
    if (changed) sky.clear = clear;
    if (light.clock) {
        SkyBaker::Light l;
        l.clock = true;
        l.dir = air.sunDir.y > -0.05f ? air.sunDir : air.moonDir;
        l.color = air.cloudSun * look.sun + air.moon * 0.9f;
        l.sky = air.ambient * 1.9f + kNightGlow * air.night;
        l.horizon = air.horizon * 0.20f + kNightGlow * (0.5f * air.night);
        l.ground = (air.ambient * 0.25f + air.sun * (0.05f * std::max(air.sunDir.y, 0.0f))) + kNightGlow * (0.2f * air.night);
        l.phase = air.night;
        sky.update(cmd, l, jump || changed, time);
        put(u.cloudNow, sky.currentTint(), 0);
        put(u.cloudBefore, sky.previousTint(), 0);
    } else {
        if (changed) sky.forget();
        // (Las nubes, más arriba, ven el sol todavía más rojo.)
        const Vec3 color = light.night ? Vec3(0.10f, 0.12f, 0.20f) * 0.8f : light.sunset ? Vec3(1.0f, 0.34f, 0.13f) * 2.6f : light.sunLight;
        sky.update(cmd, light.night ? light.moonDir : light.sunDir, color, light.night ? 1.0f : light.sunset ? -1.0f : 0.0f, time);
        put(u.cloudNow, Vec3(1, 1, 1), 0);
        put(u.cloudBefore, Vec3(1, 1, 1), 0);
    }
    u.skyInfo[0] = sky.blend();
    u.skyInfo[2] = sky.currentAge();
    u.skyInfo[3] = sky.previousAge();
    DescriptorWriter(vk->device, s.set)
        .texture(17, sky.sampler(), sky.currentView())
        .texture(18, sky.sampler(), sky.previousView())
        .texture(19, sky.repeatSampler(), sky.seaView())
        .texture(20, sky.sampler(), sky.currentDistance())
        .texture(21, sky.sampler(), sky.previousDistance());
}

// Lo de un interior: su sol, su luz de relleno y dónde están sus paredes.
void GpuRenderer::roomUniform(const FrameInput& in, const Slot& s, const Light& light, FrameUBO& u) {
    const ScenarioInfo& info = in.scenario->info();
    const SceneLights& room = *in.scenario->room();
    const Look& look = in.look;
    // Al ponerse, su luz cruza más aire: más naranja y más débil.
    put(u.sunColor, (light.sunset ? Vec3(room.sun.x * 0.7f, room.sun.y * 0.42f, room.sun.z * 0.22f) : room.sun) * look.sun, 0);
    put(u.ambient, room.ambient * look.bounce, room.sunRadius);
    if (info.program == RayProgram::City) { // sin habitación: estos huecos llevan lo suyo
        put(u.roomLo, s.lampCorner, 0);
        put(u.roomHi, Vec3(look.city.wet, room.roomHi.y, 0), 1);
    } else if (room.hasRoom) {
        put(u.roomLo, room.roomLo, 0);
        put(u.roomHi, room.roomHi, info.sky ? 1.0f : 0.0f);
    }
}

// Con el reloj: el sol o la luna de esa hora y la luz del cielo.
void GpuRenderer::clockUniform(const FrameInput& in, const Light& light, FrameUBO& u) {
    const Look& look = in.look;
    // En los interiores la luz del sol vale cuatro veces más que en los demás escenarios.
    const float k = light.interior ? 4.0f : 1.0f;
    const bool day = air.sunDir.y > -0.035f; // ... o la luna: entre medias no alumbra ninguno de los dos
    const Vec3 ambient = air.ambient + kNightGlow * air.night;
    put(u.sunTime, day ? air.sunDir : air.moonDir, in.scene.ocean.time);
    put(u.sunColor, (day ? air.sun : air.moon) * (k * look.sun), air.night);
    put(u.airSun, air.sunDir, 1);
    put(u.airMoon, air.moonDir, look.hour / 24.0f * 6.2831853f);
    const float peak = std::max({air.sun.x, air.sun.y, air.sun.z, 1e-3f});
    put(u.airSunColor, air.sun * (std::min(peak, 2.0f) / peak * 0.5f) * look.sun, k);
    put(u.airAmbient, ambient, 0);
    if (!light.interior) return;
    // Las ventanas, respecto a la luz de media tarde con la que se ajustó la escena.
    const Vec3 ref(0.114f, 0.208f, 0.415f), refWarm(0.166f, 0.180f, 0.170f);
    const Vec3 warm = air.horizon * 0.10f + air.sun * (0.05f * std::max(air.sunDir.y, 0.0f)); // el sol rebota en el jardín
    const auto ratio = [](float a, float b) { return std::min(a / b, 2.0f); };
    const Vec3 t(ratio(ambient.x + warm.x, ref.x + refWarm.x), ratio(ambient.y + warm.y, ref.y + refWarm.y), ratio(ambient.z + warm.z, ref.z + refWarm.z));
    put(u.windowTint, t, 0);
    const SceneLights& room = *in.scenario->room();
    const Vec3 fill = room.ambient;
    const float in01 = std::clamp((air.sun.x + air.sun.y) / 6.0f, 0.0f, 1.0f); // el sol que entra por la puerta
    const float lamps = lampsOn ? 0.055f : 0.0f, radius = in.scenario->info().sunRadius;
    put(u.ambient, Vec3(fill.x * (0.65f * t.x + 0.35f * in01) + lamps, fill.y * (0.65f * t.y + 0.35f * in01) + 0.72f * lamps, fill.z * (0.65f * t.z + 0.35f * in01) + 0.45f * lamps) * look.bounce,
        radius > 0 ? radius : room.sunRadius);
}
