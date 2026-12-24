// Las mallas que están siempre en la biblioteca, sea cual sea el escenario: "tetera", "coche", "hierba 0".."hierba 2" y "cristal".
#pragma once
#include <string>

class MeshLibrary;
class Mesh;

// Las dos primeras salen de un archivo; si falta alguno, se avisa y se sigue sin ella. teapot tiene que seguir viva: la usa también la
// versión CPU de la escena.
void addCommonMeshes(MeshLibrary& library, const std::string& teapotFile, const std::string& centerFile, Mesh& teapot);
