// Raytracer por GPU (versión 2): todo el render en la GPU con los RT cores.
//
// Paso 1: ventana y swapchain. Cada fotograma se limpia la imagen con un color animado.
#include "vk_context.h"

#include <chrono>
#include <cmath>
#include <cstdio>

int main() {
    VkContext vk;
    std::string err;
    if (!vk.init("Raytracer GPU", 1280, 720, err)) {
        std::fprintf(stderr, "Error: %s\n", err.c_str());
        return 1;
    }
    std::printf("Ray tracing listo: scratch alignment %u\n", vk.asProps.minAccelerationStructureScratchOffsetAlignment);

    bool running = true;
    auto start = std::chrono::steady_clock::now(), last = start;
    int frames = 0;
    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = false;
            if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE) running = false;
        }
        uint32_t idx;
        if (!vk.beginFrame(idx)) continue;
        VkCommandBuffer cmd = vk.frame().cmd;
        float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
        VkClearColorValue c{{0.5f + 0.5f * std::sin(t), 0.3f, 0.5f + 0.5f * std::cos(t), 1.0f}};
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkContext::imageBarrier(cmd, vk.swapchainImage(idx), VK_IMAGE_LAYOUT_UNDEFINED,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        vkCmdClearColorImage(cmd, vk.swapchainImage(idx), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c, 1, &range);
        VkContext::imageBarrier(cmd, vk.swapchainImage(idx), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
        vk.endFrame(idx);

        if (++frames == 60) {
            auto now = std::chrono::steady_clock::now();
            std::printf("%.1f fps\n", frames / std::chrono::duration<double>(now - last).count());
            last = now;
            frames = 0;
        }
    }
    vk.destroy();
    return 0;
}
