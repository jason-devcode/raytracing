// El plano de la ciudad y las reglas con que se llena. No hay nada puesto a mano: de una semilla salen las calles,
// los barrios, los solares y cada cosa que hay en ellos, siempre igual para la misma semilla.
//
// La costa está en +x y la ciudad crece hacia -x. Las avenidas van paralelas al mar y las calles, hacia él; entre dos
// avenidas y dos calles hay una manzana, que es la unidad que se genera y se tira (city_stream.h).
#pragma once
#include "city_moulds.h"
#include "gpu_types.h"
#include "instance_builder.h"
#include "look.h"

#include <algorithm>
#include <vector>

Vec3 cityCarColor(uint32_t seed); // el color de un coche cualquiera

// Quita de un vector lo que cumpla la condición.
template <class T, class F> void eraseIf(std::vector<T>& v, F f) { v.erase(std::remove_if(v.begin(), v.end(), f), v.end()); }

// Una copia de un molde.
struct CityItem {
    int mould;
    uint32_t seed;
    Xform m;
    Vec3 tint;
    Vec3 center;
    float radius;
};
struct CityLamp {
    Vec3 p, power; // power: radiancia x radio^2, lo que llega a un metro
    float radius;
};

struct CityBlock {
    int i = 0, j = 0;
    Vec3 lo, hi;
    bool detailed = false;
    std::vector<CityItem> big;   // suelo, edificios y farolas: lo que se ve de lejos
    std::vector<CityItem> green; // palmeras y árboles
    std::vector<CityItem> small; // lo demás (sólo si detailed)
    std::vector<CityLamp> lamps;
};

enum class Zone { Deco, Condo, Mixed, Downtown, Quiet, Park };

class CityPlan {
public:
    explicit CityPlan(const CityLook& look);
    static constexpr int kAvenues = 110, kStreets = 260; // de punta a punta, unos 9 km por 30
    // El eje de la avenida i (0: el paseo marítimo; crecen hacia el interior) y de la calle j (con signo).
    float avenueX(int i) const { return avenue[size_t(std::clamp(i, 0, kAvenues))]; }
    float streetZ(int j) const { return street[size_t(std::clamp(j + kStreets / 2, 0, kStreets))]; }
    // Media anchura de la calzada, aparcamiento incluido, y carriles por sentido.
    float avenueHalf(int i) const { return avenueLanes(i) == 2 ? 9.0f : 5.7f; }
    float streetHalf(int j) const { return streetLanes(j) == 2 ? 9.0f : 5.7f; }
    int avenueLanes(int i) const { return i % 4 == 2 ? 2 : 1; }
    int streetLanes(int j) const { return ((j % 5) + 5) % 5 == 3 ? 2 : 1; }
    int avenueAt(float x) const; // la más cercana
    int streetAt(float z) const;
    Zone zone(int i, int j) const;
    bool signalized(int i, int j) const; // ¿semáforo, o sólo un stop para los que llegan por la calle?
    float density(int i, int j) const; // 0 a 1: lo céntrica que es la manzana
    const CityLook& look() const { return cfg; }

    // i = -1: el paseo y la playa. Con o sin detalle, lo que tienen en común sale idéntico.
    CityBlock build(int i, int j, bool detailed, const CityCatalog& cat) const;

private:
    CityLook cfg;
    std::vector<float> avenue, street;
};
