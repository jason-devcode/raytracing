// Guardar en disco lo que hay en una imagen de la GPU (para el benchmark).
#pragma once
#include "vk_context.h"

#include <string>

// Copia una imagen RGBA16F (en layout GENERAL) a la CPU y la guarda como PPM de 8 bits.
// Espera a que la GPU termine: sólo para el benchmark.
bool saveImagePpm(VkContext& vk, const Image& img, const std::string& path);
bool saveImagePng(VkContext& vk, const Image& img, const std::string& path);
