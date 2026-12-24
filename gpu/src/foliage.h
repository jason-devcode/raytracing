// Plantas hechas por código: árboles y arbustos de hojas sueltas (cada hoja, dos triángulos).
//
// La UV de cada hoja dice qué es, para el shader (shadeLeaf en rt/valley.glsl): u es un número al
// azar por hoja y v va de 0 (base) a 1 (punta); v = -1 es corteza, v = 2 pétalo y v = 3 espiga.
#pragma once
#include "mesh.h"

#include <cstdint>

Mesh makeTree(uint32_t seed);                // unos 10 m de alto, con el pie en el origen
Mesh makeBush(uint32_t seed, bool flowers);  // radio 1, posado en y = 0
Mesh makeTuft(uint32_t seed);                // mata de gramíneas: 1 m de alto, abierta en fuente y con espigas
Mesh makeRock(uint32_t seed);                // radio 1, sin UV
