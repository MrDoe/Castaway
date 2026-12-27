// ImGui bring-up: the context, the dense editor theme, the GLFW/Vulkan
// backends, the font atlas, and the linear sampler the HUD's live scene
// thumbnail samples.
#include "app/app.hpp"
#include "app/game/game_ui.hpp"
#include "app/ui/style.hpp"
#include "core/paths.hpp"

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

#include <spdlog/spdlog.h>

#include <cmath>
#include <filesystem>

namespace vf {
namespace app {

// The theme tokens stay local to ImGui, so neither the world nor the renderers
// are affected by the editor skin.
void App::initImGui()
{
    const Args& args = m_args;
    // ImGui ---------------------------------------------------------------
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad; // the game's menus with a pad
    applyEditorStyle(ImGui::GetStyle());
    ImGuiStyle& style = ImGui::GetStyle();
    // Capture the authored style once, before any text-size scaling, so a
    // scale change can reset instead of compounding (ScaleAllSizes is not
    // idempotent). The UI-settings manifest key uiFontScale drives the scale.
    m_uiBaseStyle = style;

    ImGui_ImplGlfw_InitForVulkan(m_window.handle(), true);

    ImGui_ImplVulkan_InitInfo vi {};
    vi.Instance = m_ctx.instance();
    vi.PhysicalDevice = m_ctx.physicalDevice();
    vi.Device = m_ctx.device();
    vi.QueueFamily = m_ctx.graphicsFamily();
    vi.Queue = m_ctx.graphicsQueue();
    vi.MinImageCount = 3;
    vi.ImageCount = uint32_t(m_swapchain.imageCount());
    vi.DescriptorPoolSize = 128;
    vi.UseDynamicRendering = true;
    vi.PipelineRenderingCreateInfo = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
    vi.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    vi.PipelineRenderingCreateInfo.pColorAttachmentFormats = m_swapchain.formatPtr();
    vi.CheckVkResultFn = [](VkResult r) {
        if (r != VK_SUCCESS)
            spdlog::error("ImGui Vulkan backend error {}", int(r));
    };
    ImGui_ImplVulkan_Init(&vi);
    ImGui_ImplVulkan_CreateFontsTexture();
    rebuildUiFont(); // apply the startup uiFontScale (usually 1.0)



    // linear sampler for UI textures (e.g. the live scene-preview thumbnail)
    VkSamplerCreateInfo sci { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    vkCreateSampler(m_ctx.device(), &sci, nullptr, &m_uiSampler);
    m_scenePreview = getenv("VF_SCENE_PREVIEW") != nullptr;

    // AI chat
    if (!m_chatInitialized) {
        std::string aiErr;
        if (!m_chatUi.init(&aiErr))
            spdlog::warn("AI panel: OpenCode service unavailable ({})", aiErr);
        m_chatInitialized = true;
    }
}

float App::gameFontPx() const
{
    const VkExtent2D e = m_swapchain.extent();
    return std::round(gameui::textSize(gameui::unit(ImVec2(float(e.width), float(e.height)))));
}

void App::rebuildUiFont()
{
    if (!ImGui::GetCurrentContext() || !m_ctx.device())
        return;
    vkDeviceWaitIdle(m_ctx.device()); // the last frame may still draw with the old letters
    ImGui_ImplVulkan_DestroyFontsTexture();
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    ImFontConfig cfg;
    cfg.SizePixels = 13.0f * m_uiFontScale; // ImGui default pixel size
    io.Fonts->AddFontDefault(&cfg);
    // The game's own type (assets/fonts, SIL OFL): a serif for the body and for titles,
    // baked for the height of this screen (game_ui.hpp).
    {
        namespace fs = std::filesystem;
        const std::string dir = std::string(assetDir()) + "/fonts/";
        static const ImWchar ranges[] = { 0x0020, 0x00FF, 0x2013, 0x2014, 0x2018, 0x201E, 0x2022, 0x2022,
                                          0x2026, 0x2026, 0 };
        const auto load = [&](const char* file, float px) -> ImFont* {
            ImFontConfig fc;
            fc.OversampleH = fc.OversampleV = px > 30.f ? 1 : 2; // large letters need no finer copy
            std::error_code ec;
            if (!fs::exists(dir + file, ec))
                return nullptr;
            return io.Fonts->AddFontFromFileTTF((dir + file).c_str(), px, &fc, ranges);
        };
        gameui::Fonts& f = gameui::fonts();
        f.px = gameFontPx();
        f.body = load("NotoSerif-Regular.ttf", f.px);
        f.bold = load("NotoSerif-Bold.ttf", f.px);
        f.title = load("NotoSerifDisplay-Bold.ttf", std::round(f.px * 2.2f));
        if (!f.body)
            spdlog::warn("ui: the game fonts are missing from '{}'; the default font is used", dir);
    }
    // Font doubles at scale 2.0, but doubling every padding/row as well
    // wastes the pane; scale widget metrics only half as much. The sidebar
    // rail/footer/pane width scales fully (see sidebar.cpp).
    const float styleScale = 1.0f + (m_uiFontScale - 1.0f) * 0.5f;
    // Reset first: ScaleAllSizes compounds if applied repeatedly.
    ImGui::GetStyle() = m_uiBaseStyle;
    if (styleScale != 1.0f)
        ImGui::GetStyle().ScaleAllSizes(styleScale);
    ImGui_ImplVulkan_CreateFontsTexture();
    spdlog::info("ui: ImGui font rebuilt at scale {:.2f}, the game's at {:.0f} px", m_uiFontScale,
                 gameui::fonts().px);
}

} // namespace app
} // namespace vf
