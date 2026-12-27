// The film that opens a new game (tools/film): his name is asked for first,
// then it plays over the whole window, and the game begins where it ends. The
// world waits underneath and is not drawn meanwhile (frame/record_film.cpp).
#include "app/app.hpp"
#include "app/game/game_ui.hpp"

#include "film/film_reader.hpp"
#include "rhi/resources.hpp"

#include <imgui.h>
#include <imgui_impl_vulkan.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <future>

namespace vf {
namespace app {

namespace ui = gameui;

namespace {

constexpr float kSkipHold = 1.f;   // seconds a key is held to leave the film
constexpr float kHintShown = 2.5f; // how long a touch of a key shows how
constexpr float kFadeIn = 1.6f;    // the game comes up out of the film's black
constexpr float kBlack = 0.3f;     // before that: his own body finds its seat

// Any key, mouse button or pad button, but for those that are about the window.
bool anythingHeld()
{
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k) {
        const ImGuiKey key = ImGuiKey(k);
        if (key == ImGuiKey_F11 || key == ImGuiKey_F12 || key == ImGuiKey_PrintScreen ||
            key == ImGuiKey_MouseWheelX || key == ImGuiKey_MouseWheelY)
            continue;
        if (ImGui::IsKeyDown(key))
            return true;
    }
    return false;
}

} // namespace

struct GameFilm {
    vf::film::FilmReader reader;
    std::future<std::shared_ptr<vf::audio::Clip>> sound;
    // One more picture than there can be frames under way, so that none is
    // written while it is still being shown.
    struct Texture {
        vf::Image3D image {};
        ImTextureID id = 0;
    };
    std::array<Texture, kMaxFramesInFlight + 1> textures;
    size_t next = 0;
    int shown = -1; // index into textures, -1 = still black
    bool running = false;
    bool armed = false; // the key that began it has been let go
    float held = 0.f, hint = 0.f;
};

void GameFilmDelete::operator()(GameFilm* film) const { delete film; }

bool App::gameHasFilm() const
{
    const GameRuntime& g = m_game;
    std::error_code ec;
    return !g.data.film.pictures.empty() && std::filesystem::exists(g.root + "/" + g.data.film.pictures, ec);
}

// Reads ahead while he types his name.
void App::gameFilmPrepare()
{
    GameRuntime& g = m_game;
    if (g.film || !gameHasFilm())
        return;
    std::unique_ptr<GameFilm, GameFilmDelete> film(new GameFilm);
    std::string err;
    if (!film->reader.open(g.root + "/" + g.data.film.pictures, g.data.film.rate, err)) {
        spdlog::warn("film: {}", err);
        return;
    }
    film->sound = std::async(std::launch::async, [path = g.root + "/" + g.data.film.sound] {
        auto clip = std::make_shared<vf::audio::Clip>();
        std::string problem;
        if (!vf::audio::decodeClip(path, 2, *clip, problem)) {
            spdlog::warn("film: without sound: {}", problem);
            *clip = {};
        }
        return clip;
    });
    g.film = std::move(film);
}

bool App::gameFilmStart()
{
    gameFilmPrepare();
    if (!m_game.film)
        return false;
    m_game.screen = GameScreen::Film;
    return true;
}

void App::gameFilmDrop()
{
    GameRuntime& g = m_game;
    if (!g.film)
        return;
    g.audio.mixer()->film(nullptr);
    vkDeviceWaitIdle(m_ctx.device());
    for (GameFilm::Texture& t : g.film->textures) {
        if (t.id)
            ImGui_ImplVulkan_RemoveTexture((VkDescriptorSet)t.id);
        if (t.image.img)
            vf::destroyImage3D(m_ctx, t.image);
    }
    g.film.reset();
}

void App::gameFilmUpdate(float dt)
{
    GameRuntime& g = m_game;
    GameFilm* film = g.film.get();
    if (!film) {
        gameMenu("begin");
        return;
    }
    if (!film->running) {
        // both together, or the first words are lost
        if (!film->reader.ready() ||
            (film->sound.valid() && film->sound.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
            return;
        g.audio.mixer()->film(film->sound.get());
        film->running = true;
    }
    const double at = g.audio.mixer()->filmAt(); // what is heard sets the pace
    if (const vf::film::Picture* p = film->reader.due(at)) {
        GameFilm::Texture& t = film->textures[film->next];
        if (!t.image.img) {
            t.image = vf::makeImage2D(m_ctx, uint32_t(p->width), uint32_t(p->height), VK_FORMAT_R8G8B8A8_UNORM,
                                      VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
            if (t.image.view)
                t.id = (ImTextureID)ImGui_ImplVulkan_AddTexture(m_uiSampler, t.image.view,
                                                                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        if (t.id && vf::uploadToImage3D(m_ctx, t.image, p->rgba.data(), p->rgba.size())) {
            film->shown = int(film->next);
            film->next = (film->next + 1) % film->textures.size();
        }
    }

    const bool held = !g.scripted && anythingHeld();
    film->armed = film->armed || !held;
    film->held = held && film->armed ? film->held + dt : 0.f;
    film->hint = held && film->armed ? kHintShown : std::max(0.f, film->hint - dt);
    if (film->held >= kSkipHold || film->reader.over(at))
        gameMenu("begin");
}

void App::drawGameFilm()
{
    const GameFilm* film = m_game.film.get();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    dl->AddRectFilled(ImVec2(0.f, 0.f), screen, IM_COL32(0, 0, 0, 255));
    if (!film)
        return;
    if (film->shown >= 0) { // whole, with black bars on any other shape of window
        const GameFilm::Texture& t = film->textures[size_t(film->shown)];
        const float w = float(t.image.extent.width), h = float(t.image.extent.height);
        const float s = std::min(screen.x / w, screen.y / h);
        const ImVec2 a((screen.x - w * s) * 0.5f, (screen.y - h * s) * 0.5f);
        dl->AddImage(t.id, a, ImVec2(a.x + w * s, a.y + h * s));
    }
    if (film->hint > 0.f) {
        const float u = ui::unit(screen), size = ui::textSize(u);
        const int alpha = int(255.f * std::min(1.f, film->hint * 2.f));
        const std::string text = "Hold any key to skip";
        const ImVec2 m = ui::measure(ui::body(), size, text);
        const ImVec2 at(screen.x - m.x - 40.f * u, screen.y - m.y - 44.f * u);
        dl->AddText(ui::body(), size, ImVec2(at.x + 1.5f * u, at.y + 1.5f * u), IM_COL32(0, 0, 0, alpha), text.c_str());
        dl->AddText(ui::body(), size, at, IM_COL32(244, 236, 220, alpha), text.c_str());
        const float y = at.y + m.y + 8.f * u, done = std::min(1.f, film->held / kSkipHold);
        dl->AddRectFilled(ImVec2(at.x, y), ImVec2(at.x + m.x, y + 3.f * u), IM_COL32(0, 0, 0, alpha / 2));
        dl->AddRectFilled(ImVec2(at.x, y), ImVec2(at.x + m.x * done, y + 3.f * u), IM_COL32(244, 236, 220, alpha));
    }
}

// The first moments after it. True while nothing else belongs on the screen.
bool App::drawGameFadeIn()
{
    GameRuntime& g = m_game;
    if (g.fadeIn <= 0.f)
        return false;
    const float black = std::min(1.f, g.fadeIn / kFadeIn);
    ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2(0.f, 0.f), ImGui::GetIO().DisplaySize,
                                                  IM_COL32(0, 0, 0, int(255.f * black)));
    return black > 0.4f;
}

void App::gameFilmOver()
{
    if (m_game.screen == GameScreen::Film)
        m_game.fadeIn = kBlack + kFadeIn;
    m_game.letGo = m_game.screen == GameScreen::Film && !m_game.scripted;
    gameFilmDrop();
}

// The key held to leave the film would make him jump up: nothing counts until
// every key has been let go once.
bool App::gameFilmKeyHeld()
{
    m_game.letGo = m_game.letGo && anythingHeld();
    return m_game.letGo;
}

} // namespace app
} // namespace vf
