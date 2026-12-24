// El archivo de una escena (.escena): texto, una propiedad por línea, para poder leerlo, compararlo y corregirlo a mano.
//
//   escena 1
//   escenario ciudad
//   reloj 19.2
//   ciudad semilla 1986 vegetacion 1 mobiliario 1 aparcados 0.68 altura 1
//   oculto 9f3c21d07a55e012
//   entidad 3 "Banco junto al hotel"
//     padre 1
//     malla "ciudad/banco"
//     posicion 1.5 0 -3
//     giro 0 90 0
//     escala 1 1 1
//     luz 1 0.8 0.55 intensidad 4 alcance 12 radio 0.08
//
// Lo que falta vale lo de fábrica. Las líneas de una entidad que no se entienden se conservan: abrir y guardar con una versión vieja no
// pierde lo que escribió una nueva.
#pragma once
#include "scene_document.h"

#include <string>

std::string writeScene(const SceneDocument& doc);
// Si algo está mal, deja doc como estaba y en error dice qué línea.
bool readScene(const std::string& text, SceneDocument& doc, std::string& error);

bool saveScene(const std::string& path, SceneDocument& doc, std::string& error);
bool loadScene(const std::string& path, SceneDocument& doc, std::string& error);
