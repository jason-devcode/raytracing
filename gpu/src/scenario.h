// Escenarios: cada uno pone sus objetos (instancias) y sus luces en cada fotograma. Para añadir
// uno nuevo: una clase que herede de Scenario, su make...() y su número en FrameInput::scenario
// (y, si cambia el suelo o el cielo, lo que mira el shader con F.camRight.w).
#pragma once
#include "frame_input.h"
#include "instance_builder.h"

#include <memory>
#include <vector>

struct MeshGPU;

// Las mallas compartidas que pueden usar los escenarios (nullptr si no hay).
struct SceneAssets {
    const MeshGPU* teapot = nullptr;
    const MeshGPU* center = nullptr;   // el modelo del centro (el coche)
    const MeshGPU* grass[3] = {};      // parches de 1x1 m de briznas
    const MeshGPU* crystal = nullptr;  // prisma de cuarzo
};

class Scenario {
public:
    virtual ~Scenario() = default;
    // Añade los objetos del fotograma y deja en lights las luces puntuales encendidas.
    virtual void build(const FrameInput& in, const SceneAssets& assets, InstanceBuilder& out,
                       std::vector<PointLight>& lights) = 0;
    // Distancia a la que la bruma lo tapa todo.
    virtual float fogDistance(const FrameInput& in) const { return in.viewDist; }
};

std::unique_ptr<Scenario> makeSeaScenario();    // 0: el mar, la plataforma de mosaico y el mundo infinito
std::unique_ptr<Scenario> makeValleyScenario(); // 1: el valle de pasto (Frutiger Aero)

// Piezas comunes. El modelo del centro (el coche o, si no hay, la tetera) girando sobre una
// plataforma cuya cara de arriba está a la altura top.
void addCenterModel(const FrameInput& in, const SceneAssets& assets, InstanceBuilder& out, float top);
// La plaza de esferas animadas con la tetera (sin plataforma).
void addPlaza(const FrameInput& in, const SceneAssets& assets, InstanceBuilder& out);
