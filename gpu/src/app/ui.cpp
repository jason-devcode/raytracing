#include "ui.h"

#include "backends/imgui_impl_sdl2.h"
#include "backends/imgui_impl_vulkan.h"
#include "imgui.h"

#include <cmath>
#include <filesystem>

static void applyStyle() {
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 10.0f;
    s.FrameRounding = s.GrabRounding = s.PopupRounding = s.ChildRounding = 6.0f;
    s.ScrollbarRounding = 8.0f;
    s.WindowPadding = ImVec2(14, 12);
    s.FramePadding = ImVec2(8, 5);
    s.ItemSpacing = ImVec2(8, 7);
    s.WindowBorderSize = s.FrameBorderSize = 0.0f;
    ImVec4* c = s.Colors;
    const ImVec4 accent(0.95f, 0.62f, 0.25f, 1.0f);
    auto tint = [&](float a) { return ImVec4(accent.x, accent.y, accent.z, a); };
    c[ImGuiCol_WindowBg] = ImVec4(0.07f, 0.075f, 0.09f, 0.90f);
    c[ImGuiCol_PopupBg] = ImVec4(0.09f, 0.095f, 0.11f, 0.98f);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgCollapsed] = ImVec4(0.07f, 0.075f, 0.09f, 0.90f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.11f, 0.115f, 0.135f, 1.0f);
    c[ImGuiCol_FrameBg] = ImVec4(1, 1, 1, 0.07f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(1, 1, 1, 0.12f);
    c[ImGuiCol_FrameBgActive] = ImVec4(1, 1, 1, 0.17f);
    c[ImGuiCol_Header] = c[ImGuiCol_Button] = tint(0.20f);
    c[ImGuiCol_HeaderHovered] = c[ImGuiCol_ButtonHovered] = tint(0.36f);
    c[ImGuiCol_HeaderActive] = c[ImGuiCol_ButtonActive] = tint(0.52f);
    c[ImGuiCol_SliderGrab] = c[ImGuiCol_CheckMark] = accent;
    c[ImGuiCol_SliderGrabActive] = ImVec4(1.0f, 0.74f, 0.42f, 1.0f);
    c[ImGuiCol_PlotLines] = c[ImGuiCol_PlotHistogram] = accent;
}

bool UiLayer::init(VkContext& ctx, std::string& error) {
    vk = &ctx;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // no dejar un imgui.ini donde se arranque
    applyStyle();
    for (const char* f : {"/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"})
        if (std::filesystem::exists(f) && io.Fonts->AddFontFromFileTTF(f, 17.0f)) break;

    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pi.maxSets = 8;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &size;
    VK_CHECK(vkCreateDescriptorPool(vk->device, &pi, nullptr, &pool));

    VkAttachmentDescription at{};
    at.format = VK_FORMAT_R16G16B16A16_SFLOAT; // la imagen final (Overlay)
    at.samples = VK_SAMPLE_COUNT_1_BIT;
    at.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    at.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    at.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    at.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    at.initialLayout = at.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    VkSubpassDependency dep[2]{};
    dep[0] = {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
              VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0};
    dep[1] = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0};
    VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    ri.attachmentCount = 1;
    ri.pAttachments = &at;
    ri.subpassCount = 1;
    ri.pSubpasses = &sub;
    ri.dependencyCount = 2;
    ri.pDependencies = dep;
    VK_CHECK(vkCreateRenderPass(vk->device, &ri, nullptr, &pass));

    ImGui_ImplVulkan_InitInfo ii{};
    ii.ApiVersion = VK_API_VERSION_1_2;
    ii.Instance = vk->instance;
    ii.PhysicalDevice = vk->physical;
    ii.Device = vk->device;
    ii.QueueFamily = vk->queueFamily;
    ii.Queue = vk->queue;
    ii.DescriptorPool = pool;
    ii.RenderPass = pass;
    ii.MinImageCount = ii.ImageCount = 3;
    ii.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    if (!ImGui_ImplSDL2_InitForVulkan(vk->window) || !ImGui_ImplVulkan_Init(&ii)) {
        error = "No se pudo iniciar ImGui";
        return false;
    }
    return true;
}

void UiLayer::event(const SDL_Event& e) { ImGui_ImplSDL2_ProcessEvent(&e); }
bool UiLayer::wantsMouse() const { return ImGui::GetIO().WantCaptureMouse; }
bool UiLayer::wantsKeyboard() const { return ImGui::GetIO().WantTextInput; }

void UiLayer::loadingScreen(const char* title, float progress, const char* step) {
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), size, IM_COL32(8, 9, 12, 190));
    ImGui::SetNextWindowPos(ImVec2(0.5f * size.x, 0.5f * size.y), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(460, 0));
    ImGui::Begin("##cargando", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PushFont(ImGui::GetFont());
    ImGui::SetWindowFontScale(1.5f);
    ImGui::TextUnformatted(title);
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopFont();
    ImGui::Spacing();
    ImGui::ProgressBar(progress, ImVec2(-1, 8), "");
    // Un punto que gira: aunque la barra esté quieta, se ve que sigue vivo.
    const float t = float(ImGui::GetTime()), r = 6.0f;
    const ImVec2 at = ImGui::GetCursorScreenPos(), c(at.x + r + 2, at.y + 11);
    for (int i = 0; i < 8; ++i) {
        const float a = 0.785398f * float(i), k = 0.5f + 0.5f * std::cos(a - 6.0f * t);
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(c.x + r * std::cos(a), c.y + r * std::sin(a)), 1.6f, IM_COL32(242, 158, 64, int(40 + 215 * k * k)));
    }
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 26);
    ImGui::TextDisabled("%s", step);
    ImGui::SameLine(ImGui::GetWindowWidth() - 58);
    ImGui::TextDisabled("%3.0f %%", double(progress) * 100);
    ImGui::End();
}

void UiLayer::discard() { ImGui::EndFrame(); }

void UiLayer::begin() {
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();
}

void UiLayer::draw(VkCommandBuffer cmd, const Image& target) {
    ImGui::Render();
    ImDrawData* data = ImGui::GetDrawData();
    if (!data || data->CmdListsCount == 0) return;
    VkFramebuffer& fb = frame[vk->slot()]; // el de este hueco ya no lo usa la GPU
    if (fb) vkDestroyFramebuffer(vk->device, fb, nullptr);
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fi.renderPass = pass;
    fi.attachmentCount = 1;
    fi.pAttachments = &target.view;
    fi.width = target.width;
    fi.height = target.height;
    fi.layers = 1;
    VK_CHECK(vkCreateFramebuffer(vk->device, &fi, nullptr, &fb));
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = pass;
    bi.framebuffer = fb;
    bi.renderArea.extent = {target.width, target.height};
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    ImGui_ImplVulkan_RenderDrawData(data, cmd);
    vkCmdEndRenderPass(cmd);
}

void UiLayer::destroy() {
    if (!vk) return;
    vkDeviceWaitIdle(vk->device);
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    for (VkFramebuffer f : frame)
        if (f) vkDestroyFramebuffer(vk->device, f, nullptr);
    vkDestroyRenderPass(vk->device, pass, nullptr);
    vkDestroyDescriptorPool(vk->device, pool, nullptr);
    vk = nullptr;
}
