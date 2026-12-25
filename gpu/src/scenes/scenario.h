// Escenarios. Cada uno dice cómo es (ScenarioInfo), cómo se carga, dónde empieza la cámara, qué hay en cada fotograma y con qué acabado
// se revela. El resto del programa no sabe cuál está puesto.
//
// Para añadir uno: una clase que herede de Scenario, su make...() y una línea en makeScenarios() (scenario.cpp).
#pragma once
#include "fly_camera.h"
#include "frame_input.h"
#include "instances.h"
#include "mesh.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

class MeshLibrary;
class SceneLoader;

// Qué programa traza los rayos: cada uno lleva sólo lo que necesita.
enum class RayProgram { Outdoor, Interior, City, Material, Count };

struct ScenarioInfo {
    const char* id;        // para --escenario y los archivos de escena
    const char* title;
    const char* alias = ""; // otro nombre que también vale
    int shader = 0;        // F.camRight.w: qué suelo y qué cielo pone el shader
    RayProgram program = RayProgram::Outdoor;
    bool sky = true;       // se ve el cielo
    bool sunset = false;   // sin reloj, su "día" es un atardecer
    bool dayNight = true;  // sin reloj, se puede cambiar entre día y noche
    bool ocean = false;    // hay mar con oleaje
    bool clock = false;    // de fábrica, con el reloj
    bool cityLights = false; // cientos de farolas, con su propia rejilla (city_lights.h)
    bool camera = false;   // siempre a través de la cámara HDR
    float fog = 0;         // a qué distancia lo tapa todo la bruma (0: la que se elija en el panel)
    float clouds = 1;      // cuántas nubes, frente a lo normal
    float sunRadius = 0;   // con el reloj, el radio aparente del sol (0: el del escenario)
    float maxSpeed = 20;   // de la cámara, en el panel
};

// Las luces y la cámara de una escena exportada con gpu/tools/export_blend.py (el fichero .luces).
struct SceneLights {
    std::vector<EmitterGPU> emitters;
    size_t nightFrom = SIZE_MAX;  // de ahí en adelante son lámparas: sólo se encienden de noche
    std::string nightGlass;       // ... y el material de su globo
    Vec3 sunDir{0, 1, 0}, sun{0, 0, 0}; // el sol que entra por las ventanas (0 = no hay); irradiancia / pi
    float sunRadius = 0.005f;           // tangente de su radio aparente
    Vec3 ambient{0.010f, 0.014f, 0.020f};
    bool hasRoom = false; // la habitación tiene un exterior con cielo
    Vec3 roomLo, roomHi;
    // Lo que se repite mucho (plantas, césped): moldes y sus copias (el fichero .copias).
    struct Copy {
        int mould;
        Xform m;
    };
    std::vector<std::string> moulds;
    std::vector<Copy> copies;
    void loadCopies(const std::string& path); // si no existe, no hay
    bool inside(const Vec3& p) const {
        return !hasRoom || (p.x > roomLo.x && p.y > roomLo.y && p.z > roomLo.z && p.x < roomHi.x && p.y < roomHi.y && p.z < roomHi.z);
    }
    bool hasCamera = false;
    Vec3 camPos, camDir;
    float camFov = 50.0f; // vertical, en grados
    bool load(const std::string& path, std::string& error);
};

// Dónde están los modelos de cada uno.
struct ScenePaths {
    std::string center, garage, pavilion, study, city;
};

// Lo que recibe un escenario para poner los objetos de un fotograma.
struct BuildContext {
    const FrameInput& in;
    const MeshLibrary& meshes;
    InstanceStore& store;
    InstanceBuilder& out;
    std::vector<PointLight>& lights; // las puntuales, encendidas
    const std::vector<ObjectId>& hidden; // lo que se ha escondido en el editor (ordenado)
    uint32_t hiddenVersion = 0;
};

// Lo que hay detrás de un ObjectId.
struct ObjectInfo {
    std::string name;
    std::string mesh; // su nombre en la biblioteca, para poder ponerlo como entidad
    Xform world;
    Vec3 tint{1, 1, 1};
};

// Algo que pone objetos en la escena.
class ObjectSource {
public:
    virtual ~ObjectSource() = default;
    // Añade los objetos del fotograma y deja en ctx.lights las luces puntuales encendidas.
    virtual void build(BuildContext& ctx) = 0;
};

class Scenario : public ObjectSource {
public:
    virtual const ScenarioInfo& info() const = 0;

    // Los que usan modelos aparte: si están en el disco, y meterlos en la tarjeta. Sólo cabe uno grande a la vez.
    virtual bool available() const { return true; }
    virtual bool heavy() const { return false; }
    virtual bool load(SceneLoader&, std::string&) { return true; }
    virtual void unload() {}
    bool loaded = false; // lo lleva quien los carga

    // Al entrar.
    virtual void start(FlyCamera& camera, Look& look, bool& night) const;
    // Los interiores: sus luces de área, su sol y su habitación.
    virtual const SceneLights* room() const { return nullptr; }
    // ¿Ese punto está al aire libre? (en los que se ajustaron para verse por dentro hay que cerrar el diafragma)
    virtual bool outside(const Vec3&) const { return false; }
    // El acabado propio: retoca el del panel.
    virtual void grade(Look&, bool /*night*/) const {}
    // Números suyos para el shader (F.roomLo y F.roomHi). Sólo si no tiene habitación.
    virtual void shaderParams(const Look&, float /*lo*/[4], float /*hi*/[4]) const {}
    // Sus controles (con ImGui). Devuelve si lo cambiado obliga a empezar la imagen de cero.
    virtual bool panel(Look&) { return false; }
    // Qué es algo que él mismo ha puesto.
    virtual std::optional<ObjectInfo> describe(ObjectId) const { return std::nullopt; }
};

// Los números de shader que le interesan (los mismos en rt/valley.glsl).
inline const Vec3 kSunsetDir(0.80f, 0.15f, -0.60f); // hacia el sol del atardecer

using ScenarioList = std::vector<std::unique_ptr<Scenario>>;
ScenarioList makeScenarios(const ScenePaths& paths);
int findScenario(const ScenarioList& list, const std::string& id); // -1 si no hay

std::unique_ptr<Scenario> makeSeaScenario();       // el mar, la plataforma de mosaico y el mundo infinito
std::unique_ptr<Scenario> makeValleyScenario();    // el valle de pasto (Frutiger Aero)
std::unique_ptr<Scenario> makeGarageScenario(const std::string& file);
std::unique_ptr<Scenario> makeStudyScenario(const std::string& file);    // con sol y jardín
std::unique_ptr<Scenario> makePavilionScenario(const std::string& file); // el pabellón de cristal en el parque
std::unique_ptr<Scenario> makePlaneScenario(const std::string& folder); // un plano, para probar materiales
std::unique_ptr<Scenario> makeCityScenario(const std::string& folder, const std::string& carFile);

// Pieza común: el modelo del centro (el coche o, si no hay, la tetera) girando sobre una plataforma cuya cara de arriba está a la
// altura top.
void addCenterModel(BuildContext& ctx, float top);
