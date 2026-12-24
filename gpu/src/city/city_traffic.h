// El tráfico y los semáforos. Sólo hay coches alrededor de la cámara: entran por el borde de esa zona y desaparecen al
// salir de ella. Cada uno mira al de delante y al semáforo (modelo IDM de Treiber, 2000) y en los cruces sigue recto o
// tuerce a la derecha.
#pragma once
#include "city_layout.h"

#include <map>
#include <vector>

enum class SignalColor { Green, Yellow, Red };

class CityTraffic {
public:
    struct Car {
        int mould = -1;
        uint32_t seed = 0;
        Vec3 color;
        float half = 2.3f;           // la mitad de su largo
        float s = 0, v = 0, want = 12; // por dónde va, velocidad y la que le gustaría llevar
        bool braking = false;
        // Mientras tuerce: una curva de Bézier.
        Vec3 p0, p1, p2;
        float turnAt = 0, turnLength = 0;
        // Dónde está, para dibujarlo.
        Vec3 pos, dir;
        Xform now, before;
        bool placed = false;
    };
    void update(const CityPlan& plan, const CityCatalog& catalog, const Vec3& camera, float time, float dt, float density);
    const std::vector<const Car*>& cars() const { return list; }
    // avenue: para los que van por la avenida; si no, los de la calle.
    static SignalColor signal(int i, int j, bool avenue, float time);

private:
    // Un carril: el de la avenida (o calle) index, en el sentido dir, contado desde el eje.
    struct LaneKey {
        bool avenue;
        int index, dir, lane;
        bool operator<(const LaneKey& o) const { return std::tie(avenue, index, dir, lane) < std::tie(o.avenue, o.index, o.dir, o.lane); }
    };
    struct Lane {
        std::vector<Car> cars; // por orden: el primero es el que va delante
        float gap = 30;        // hueco que dejará el próximo en entrar
        bool used = false;
    };
    Car make(const CityCatalog& catalog);
    void place(Car& c, const Vec3& p, const Vec3& dir);

    std::map<LaneKey, Lane> lanes;
    struct Turning {
        Car car;
        LaneKey to;
    };
    std::vector<Turning> turning;
    std::vector<const Car*> list;
    uint32_t dice = 12345;
};
