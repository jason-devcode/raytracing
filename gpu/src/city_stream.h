// La ciudad entera no existe a la vez en ninguna parte: sólo las manzanas de alrededor. Unos hilos las generan según
// se acerca la cámara (city_layout.h), primero las más próximas, y las que se quedan atrás se tiran.
//
// Cada manzana tiene dos estados: lejana (suelo, edificios, farolas y árboles) y detallada (todo lo demás).
#pragma once
#include "city_layout.h"

#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

class CityStream {
public:
    CityStream(const CityLook& look, const CityCatalog& catalog);
    ~CityStream();
    const CityPlan& plan() const { return cityPlan; }
    // Pide lo que falta alrededor de la cámara, recoge lo que ya esté y tira lo que sobra.
    void update(const Vec3& camera, float reach);
    // Espera a que esté todo lo pedido (al entrar).
    void finish(const Vec3& camera, float reach);
    const std::vector<std::shared_ptr<const CityBlock>>& blocks() const { return ready; }
    int version() const { return changes; } // cambia cuando cambia blocks()
    size_t pending() const { return waiting; }
    static constexpr float kDetail = 230.0f; // a esta distancia, en metros, aparece el detalle

private:
    using Key = std::pair<int, int>;
    struct Job {
        Key key;
        bool detailed;
        float distance;
    };
    struct Entry {
        std::shared_ptr<const CityBlock> block;
        bool asked = false, askedDetail = false;
    };
    float distance(int i, int j, const Vec3& p) const;
    void work();

    CityPlan cityPlan;
    const CityCatalog& catalog;
    std::map<Key, Entry> entries;
    std::vector<std::shared_ptr<const CityBlock>> ready;
    int changes = 0;
    size_t waiting = 0;
    Vec3 lastAt{1e9f, 0, 0};
    float lastReach = 0;

    std::mutex lock;
    std::condition_variable wake;
    std::vector<Job> jobs; // la más cercana, al final
    std::vector<std::shared_ptr<const CityBlock>> done;
    bool stop = false;
    std::vector<std::thread> workers;
};
