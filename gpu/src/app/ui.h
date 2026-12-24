// El panel de controles (Dear ImGui, third_party/imgui). Se dibuja encima de la imagen final, a la
// resolución de la ventana. Esta clase sólo pone ImGui en marcha; qué controles hay está en
// panel.cpp, que es parte de App.
#pragma once
#include "vk_context.h"

class UiLayer {
public:
    bool init(VkContext& vk, std::string& error);
    void destroy();
    void event(const SDL_Event& e);
    bool wantsMouse() const;    // el ratón está sobre el panel
    bool wantsKeyboard() const; // se está escribiendo en una casilla
    void loadingScreen(const char* title, float progress, const char* step); // a toda la ventana
    void discard();             // no hubo fotograma: cerrar lo que abrió begin()
    void begin();               // antes de crear los controles de este fotograma
    // Graba el panel sobre target, que está en TRANSFER_SRC y así se queda.
    void draw(VkCommandBuffer cmd, const Image& target);

private:
    VkContext* vk = nullptr;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkRenderPass pass = VK_NULL_HANDLE;
    VkFramebuffer frame[VkContext::kFramesInFlight] = {};
};
