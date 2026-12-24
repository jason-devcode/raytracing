// Cámara libre controlada con teclado y ratón. La comparten la versión CPU y la GPU.
//   W A S D  moverse (Shift = correr)   Q / E  bajar / subir
//   flechas  girar                      ratón  mirar (arrastrando con el botón izquierdo)
#pragma once
#include "raytracer.h"
#include <SDL2/SDL.h>
#include <algorithm>
#include <cmath>

// Cámara libre: posición + dos ángulos (yaw = girar a los lados, pitch = mirar arriba/abajo).
struct FlyCamera {
    Vec3 pos{7.0f, 2.2f, 0.0f};
    float yaw = 3.14159265f; // mirando hacia -x, al centro de la plaza
    float pitch = -0.2f;
    float fov = 50.0f; // campo de visión vertical, en grados
    float speed = 6.0f; // metros por segundo (con Shift, el triple)
    float minY = 1.0f; // no meterse bajo las olas
    float maxY = 60.0f;

    Vec3 forward() const {
        return {std::cos(pitch) * std::cos(yaw), std::sin(pitch), std::cos(pitch) * std::sin(yaw)};
    }
    Camera toCamera(float aspect) const { return Camera::lookAt(pos, pos + forward(), fov, aspect); }

    // Mueve la cámara según las teclas pulsadas ahora mismo. dt en segundos.
    void update(const Uint8* keys, float dt) {
        const float speed = (keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]) ? 3.0f * this->speed : this->speed;
        // Avanzar y desplazarse lateralmente en horizontal, aunque se mire hacia arriba/abajo.
        Vec3 fwd(std::cos(yaw), 0.0f, std::sin(yaw));
        Vec3 right(-std::sin(yaw), 0.0f, std::cos(yaw));
        Vec3 move(0, 0, 0);
        if (keys[SDL_SCANCODE_W]) move += fwd;
        if (keys[SDL_SCANCODE_S]) move += -fwd;
        if (keys[SDL_SCANCODE_D]) move += right;
        if (keys[SDL_SCANCODE_A]) move += -right;
        if (keys[SDL_SCANCODE_E]) move += Vec3(0, 1, 0);
        if (keys[SDL_SCANCODE_Q]) move += Vec3(0, -1, 0);
        if (length(move) > 0) pos += normalize(move) * (speed * dt);
        pos.y = std::clamp(pos.y, minY, maxY);

        const float turn = 1.8f * dt; // radianes por segundo con las flechas
        if (keys[SDL_SCANCODE_LEFT]) yaw -= turn;
        if (keys[SDL_SCANCODE_RIGHT]) yaw += turn;
        if (keys[SDL_SCANCODE_UP]) pitch += turn;
        if (keys[SDL_SCANCODE_DOWN]) pitch -= turn;
        clampPitch();
    }
    void look(float dx, float dy) {
        yaw += dx * 0.0035f;
        pitch -= dy * 0.0035f;
        clampPitch();
    }
    void zoom(float steps) { fov = std::clamp(fov * std::pow(0.9f, steps), 8.0f, 90.0f); }
    void lookToward(const Vec3& d) {
        yaw = std::atan2(d.z, d.x);
        pitch = std::asin(std::clamp(d.y / length(d), -1.0f, 1.0f));
    }
    void clampPitch() { pitch = std::clamp(pitch, -1.45f, 1.45f); }
};

