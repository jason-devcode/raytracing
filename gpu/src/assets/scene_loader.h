// Cargar un escenario grande sin que la ventana se quede colgada: leer archivos y descomprimir texturas va en otros hilos, y mientras
// tanto se dibuja una barra de progreso. Subirlo a la tarjeta tiene que hacerse en el hilo principal, pero entre textura y textura
// también se dibuja.
#pragma once
#include "mesh.h"

#include <functional>
#include <string>
#include <vector>

class MeshLibrary;

class SceneLoader {
public:
    using Screen = std::function<void(const char* title, float progress, const char* step)>;
    SceneLoader(MeshLibrary& library, Screen screen, std::function<bool(std::string&)> cityProgram)
        : meshes(library), prepareCityProgram(std::move(cityProgram)), screen(std::move(screen)) {}

    MeshLibrary& meshes;
    // Compila el programa de la ciudad, que la primera vez tarda. Se puede llamar desde otro hilo.
    std::function<bool(std::string&)> prepareCityProgram;

    void show(const char* title, float progress, const char* step) { screen(title, progress, step); }

    // Lee un modelo y sus moldes (mismo nombre, más "_molde") y se los pasa a upload, ya dentro de un lote de la biblioteca.
    using Upload = std::function<bool(const Mesh& mesh, const std::vector<Mesh>& moulds)>;
    bool model(const std::string& file, const char* title, const std::vector<std::string>& moulds, const Upload& upload, std::string& error);

private:
    Screen screen;
};
