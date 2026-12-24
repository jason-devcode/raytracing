// Escenarios: cada uno pone sus objetos (instancias) y sus luces en cada fotograma. Para añadir
// uno nuevo: una clase que herede de Scenario, su make...() y su número en FrameInput::scenario
// (y, si cambia el suelo o el cielo, lo que mira el shader con F.camRight.w).
#pragma once
#include "frame_input.h"
#include "instance_builder.h"
#include "mesh.h"

#include <memory>
#include <string>
#include <vector>

struct MeshGPU;
struct SceneLights;
struct CityCatalog;
class MeshLibrary;

// Las mallas compartidas que pueden usar los escenarios (nullptr si no hay).
struct SceneAssets {
    const MeshGPU* teapot = nullptr;
    const MeshGPU* center = nullptr;   // el modelo del centro (el coche)
    const MeshGPU* grass[3] = {};      // parches de 1x1 m de briznas
    const MeshGPU* crystal = nullptr;  // prisma de cuarzo
    const MeshGPU* interior = nullptr; // la escena de Blender del escenario de interior que toque
    const SceneLights* room = nullptr;   // ... sus luces y copias,
    std::vector<const MeshGPU*> moulds;  // ... y las mallas de los moldes
    const MeshGPU* pavilion = nullptr; // el edificio del escenario del pabellón
    const MeshGPU* windows = nullptr;  // ... y sus vidrios
    const MeshGPU* trees[3] = {};      // foliage.h
    const MeshGPU* bushes[3] = {};     // el primero verde; los otros, con flores
    const MeshGPU* tuft = nullptr;
    const MeshGPU* rock = nullptr;
    const CityCatalog* city = nullptr; // los moldes de la ciudad, y dónde están sus mallas
    const MeshLibrary* library = nullptr;
};

class Scenario {
public:
    virtual ~Scenario() = default;
    // Añade los objetos del fotograma y deja en lights las luces puntuales encendidas.
    virtual void build(const FrameInput& in, const SceneAssets& assets, InstanceBuilder& out,
                       std::vector<PointLight>& lights) = 0;
    // Distancia a la que la bruma lo tapa todo.
    virtual float fogDistance(const FrameInput& in) const { return in.viewDist; }
    // Interior: sin sol ni cielo; se traza con la variante raytrace_interior del shader.
    virtual bool interior() const { return false; }
    // ... pero con ventanas o jardín: hace falta el cielo.
    virtual bool sky() const { return !interior(); }
    // De día, atardecer en vez de mediodía.
    virtual bool sunset() const { return false; }
};

std::unique_ptr<Scenario> makeSeaScenario();    // 0: el mar, la plataforma de mosaico y el mundo infinito
std::unique_ptr<Scenario> makeValleyScenario(); // 1: el valle de pasto (Frutiger Aero)

std::unique_ptr<Scenario> makeInteriorScenario(bool garden); // 2: una escena de interior de Blender (el garaje)
// 4: otra igual, con sol (el estudio)
std::unique_ptr<Scenario> makePavilionScenario(); // 3: el pabellón de cristal en el parque
Mesh makePavilionWindows();
std::unique_ptr<Scenario> makeCityScenario(); // 5: la ciudad

inline constexpr int kScenarioCount = 6;
inline const Vec3 kSunsetDir(0.80f, 0.15f, -0.60f); // hacia el sol del atardecer

// Las luces y la cámara de una escena exportada con gpu/tools/export_blend.py (el fichero .luces).
struct SceneLights {
    std::vector<EmitterGPU> emitters;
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

// Las lámparas del estudio (la del techo, el farol de la mesa y las guirnaldas de la terraza), como emisores.
void addStudyLamps(std::vector<EmitterGPU>& out);

// Piezas comunes. El modelo del centro (el coche o, si no hay, la tetera) girando sobre una
// plataforma cuya cara de arriba está a la altura top.
void addCenterModel(const FrameInput& in, const SceneAssets& assets, InstanceBuilder& out, float top);
// La plaza de esferas animadas con la tetera (sin plataforma).
void addPlaza(const FrameInput& in, const SceneAssets& assets, InstanceBuilder& out);
