// Panel flotante con los atajos de teclado y el estado actual de cada opción. Plegado es sólo
// una etiqueta pequeña ("H · ver atajos"); desplegado, la lista completa.
//
// El texto se dibuja en la CPU con FreeType (con acentos y símbolos) en una imagen RGBA
// pequeña, que sólo se regenera cuando cambia algo. En cada fotograma, un compute shader la
// pega con transparencia sobre la imagen final a la resolución de la ventana, así que el
// texto sale nítido aunque se renderice a menos resolución.
#pragma once
#include "compute_pipeline.h"
#include "vk_context.h"

#include <functional>
#include <string>
#include <vector>

class Overlay {
public:
    struct Row {
        std::string key;   // "W A S D"
        std::string desc;  // "moverse (Shift: correr)"
        std::string value; // estado actual, resaltado ("TAA", "noche"...); puede estar vacío
    };

    bool init(VkContext& vk, std::string& error);
    void destroy();
    // Cambia el contenido; sólo se vuelve a dibujar si es distinto del actual.
    void setContent(const std::string& title, const std::vector<Row>& rows);
    void toggle() { shown = !shown; }
    bool visible() const { return shown; }

    // Lleva src a la imagen de la swapchain (estirándola) y, si el panel está visible, lo pega
    // encima. src debe estar en layout GENERAL y vuelve a quedar en GENERAL.
    void present(VkCommandBuffer cmd, const Image& src, VkImage swapImage, VkExtent2D extent,
                 const std::function<void(VkCommandBuffer, const Image&)>& extra = {}); // extra: algo más encima

private:
    void rasterize();
    void upload();
    void writeDescriptors();

    VkContext* vk = nullptr;
    void* ftLibrary = nullptr; // FT_Library (opaco aquí para no arrastrar FreeType a la cabecera)
    void* ftFace = nullptr;    // FT_Face
    bool shown = true;

    std::string title;
    std::vector<Row> rows;
    std::vector<uint8_t> pixels; // RGBA8 del panel
    uint32_t panelW = 0, panelH = 0;
    bool dirty = false;

    Image panelImg, target; // target: imagen final a la resolución de la ventana
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    ComputePipeline pipe;
};
