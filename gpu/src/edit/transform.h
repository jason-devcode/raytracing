// Posición, giro y tamaño de una entidad, y su paso a matriz y vuelta.
#pragma once
#include "math.h"

using Xform = float[3][4]; // objeto -> mundo, 3x4 por filas

struct Transform {
    Vec3 position{0, 0, 0};
    Vec3 rotation{0, 0, 0}; // en grados: x cabeceo, y rumbo, z alabeo. Se aplica z, luego x y luego y
    Vec3 scale{1, 1, 1};
};

void toMatrix(const Transform& t, Xform& m);
// Falso si la matriz tiene algo que no cabe en un Transform (está sesgada).
bool fromMatrix(const Xform& m, Transform& t);
void multiply(const Xform& a, const Xform& b, Xform& out); // out = a * b: primero b
bool invert(const Xform& m, Xform& out);
