// Los moldes de la ciudad: todo lo que se repite en ella. Edificios, palmeras, coches, rótulos y señales se
// modelan aquí por código; el mobiliario son piezas escaneadas (tools/ciudad_descarga.py). Dónde va cada uno lo
// decide city_layout.h.
#pragma once
#include "mesh.h"

#include <atomic>
#include <string>
#include <vector>

// Qué clase de cosa es un molde: las reglas de colocación piden "un banco" o "un hotel" y se elige uno de ellos.
enum class CityKind {
    Deco, Apartment, Tower, Office, Shop, House,                      // edificios
    Palm, Tree, Bush, Hedge, Flowers, GrassPatch,                                 // vegetación
    Lamp, WallLamp, Bench, OldBin, Hydrant, Cabinet, Bag, Carton, Barrier, Manhole, // calle
    Signal, StreetSign, Dash, Crossing, StopLine, BusStop, Table, Chair,
    Aircon, Duct, RoofBox, Tank, Antenna,                             // azoteas
    Meter, NewsBox, MailBox, BikeRack, SignPost, ABoard, Cone, Planter, PowerPole, Wire, Litter, Drain, Arrow, Camera, Bus, Moto, // más calle
    Dumpster, Wheelie, FencePanel, ChainPanel, Understory, Weed, FlowerTree, Billboard, Vending, FoodCart, RoadWorks, Boat, Picnic, // parcelas y solares
    YellowLine, Stud, StopSign, MailPost,
    Umbrella, Lounger, Lifeguard, Buoy,                               // playa
    Car, ParkedCar, HeadLight, TailLight, SignalLight,                // tráfico
    Unit, Walk, Kerb, Corner, Tactile,                                                 // suelos: piezas de 1 m que se estiran
    Count
};

// Una pieza que va colgada de un edificio: se coloca como una copia más de su molde.
struct CityHook {
    CityKind kind;
    Vec3 at;
    float yaw;
    float scale = 1;
};

struct CityMould {
    CityKind kind;
    std::string name;
    Vec3 lo, hi;                 // lo que ocupa. La fachada mira a +z, con la puerta en z = 0
    std::vector<Vec3> lamps;     // dónde da luz, si la da
    Vec3 lampColor{0, 0, 0};
    float lampRadius = 0.05f;
    int floors = 0;
    std::vector<CityHook> hooks;
    Vec3 front{0, 0, 0}, rear{0, 0, 0}; // coches: dónde van el faro y el piloto izquierdos
    int surface = 0;             // suelos: cuál (ver kSurface... en rt/city.glsl)
    int mesh = -1;               // su número en la biblioteca, cuando ya está en la tarjeta
};

struct CityCatalog {
    std::vector<CityMould> moulds;
    std::vector<std::vector<int>> byKind = std::vector<std::vector<int>>(size_t(CityKind::Count));
    const std::vector<int>& of(CityKind k) const { return byKind[size_t(k)]; }
    int pick(CityKind k, uint32_t random) const { return of(k).empty() ? -1 : of(k)[random % of(k).size()]; }
};

// Sólo CPU: se llama desde el hilo de carga. materials: la malla que lleva los materiales comunes. Las que traen los
// suyos (las escaneadas) van en meshes con own = true.
inline constexpr int kCityReliefs = 22;
inline constexpr float kCityCorner = 3.4f; // radio de las esquinas de las aceras
struct CityMeshes {
    Mesh materials; // los últimos kCityReliefs son los que tienen altura (kRelief...)
    std::vector<Mesh> meshes; // una por molde
    std::vector<bool> own;
};
bool buildCityMoulds(const std::string& folder, const std::string& carFile, CityCatalog& catalog, CityMeshes& out,
                     std::atomic<int>& done, std::string& error);
