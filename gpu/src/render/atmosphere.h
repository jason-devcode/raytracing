// La atmósfera, calculada con física: de dónde salen el color del cielo y el del sol a cualquier hora.
//
// La luz del sol choca con las moléculas del aire (Rayleigh: mucho más con el azul, por eso el cielo lo es),
// con el polvo y la humedad (Mie: igual con todos los colores y casi toda hacia delante, el resplandor blanco
// alrededor del sol) y con el ozono, que se come el naranja (sin él, el cenit del crepúsculo sería amarillento).
// Con el sol bajo cruza cientos de kilómetros de aire y sólo llega lo rojo. Es el modelo de Bruneton y de
// Hillaire (2020): dos tablas que no dependen de la hora (cuánta luz sobrevive a un camino y cuánta llega de
// los rebotes de segundo orden en adelante) y, para cada posición del sol, el cielo entero en una imagen.
//
// Todo en la CPU: el cielo de una hora son unos milisegundos, y los mismos números dan la luz ambiente.
#pragma once
#include "math.h"

#include <vector>

class Atmosphere {
public:
    // El cielo en una imagen: x = ángulo con el rumbo del sol (0 a 180 grados: es simétrico), y = raíz de la
    // altura sobre el horizonte (más filas cerca de él, donde cambia deprisa). RGBA de 32 bits.
    static constexpr int kWidth = 128, kHeight = 96;

    struct State {
        Vec3 sunDir, moonDir;
        // Todo en las unidades de los escenarios: con el sol alto, su luz vale 2 (irradiancia / pi).
        Vec3 sun;          // la luz del sol que llega al suelo
        Vec3 moon;         // la de la luna
        Vec3 ambient;      // la media del cielo
        Vec3 horizon;      // el horizonte por donde está el sol
        Vec3 cloudSun;     // la del sol a la altura de las nubes, que lo ven ponerse más tarde
        float night = 0;   // 0 de día, 1 noche cerrada
        float moonPhase = 1; // parte iluminada
        std::vector<float> sky;
    };

    void init();
    // hour: 0 a 24.
    static Vec3 sunAt(float hour);
    static Vec3 moonAt(float hour);
    void compute(const Vec3& sunDir, const Vec3& moonDir, State& out) const;

private:
    Vec3 transmittance(float height, float cosZenith) const; // hasta fuera de la atmósfera
    Vec3 multiple(float height, float cosSun) const;
    // La luz que llega por la dirección con ese coseno con el cenit, a azimuth radianes del sol.
    Vec3 radiance(float height, float cosView, float azimuth, float cosSun, int steps) const;
    std::vector<Vec3> transLut, multiLut;
};
