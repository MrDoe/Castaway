// What goes on in her (game.json sophia.heart, src/game/sophia_heart.hpp): from time
// to time she says so by herself, each thing once, and he answers. What she holds
// against him from the start he has to make up for: time does not do it.
#include "app/app.hpp"
#include "app/game/game_helpers.hpp"
#include "game/sophia_heart.hpp"
#include "game/sophia_regard.hpp"

#include <algorithm>

namespace vf {
namespace app {

using namespace game_detail;

// A line by its id, as it was recorded; one of hers that is not, in the voice made for her.
void App::sophiaSaysLine(const std::string& id)
{
    GameRuntime& g = m_game;
    const auto it = g.data.audio.lines.find(id);
    if (it == g.data.audio.lines.end())
        return;
    if (!g.data.sophiaSpeaks(id)) {
        gameMessage("@" + id);
        return;
    }
    const std::string& words = it->second.words;
    spdlog::info("game: sophia says of her own accord: {}", words);
    if (!g.data.audio.voices.count(id) && !g.scripted) {
        sophiaVoiceNew(words);
        return;
    }
    g.chatLog.push_back({ "Sophia", words });
    g.mind.saying = words;
    sophiaFeels({}, words);
    gameSpeak(id);
}

void App::sophiaHeartTick(float dist, float dt, bool agency)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const vf::game::SophHeartDef& def = g.data.sophiaHeart;
    if (vf::game::grudgeBegins(g.data, g.state)) {
        spdlog::info("game: sophia is angry with him ({:.0f}%)", def.grudgeLevel);
        gameSave();
    }
    for (const std::string& f : vf::game::grudgeAmends(g.data, g.state)) {
        spdlog::info("game: he makes up for it ('{}')", f);
        sophiaRegardNote(def.amendKind, "(" + f + ")");
    }
    if (!agency || def.moments.empty() || !g.state.has("done:sophia_talk"))
        return;
    if (m.heartIn < 0.f)
        m.heartIn = def.first;
    const bool free = m.order == "none" || m.order == "follow" || m.order == "stay";
    if (!free || g.screen != GameScreen::Playing || !g.worldReady || g.inTalk() || g.herTurn() || g.staging ||
        g.sophiaBrings() || sophiaLying() || sophiaSwimming() || m.dressStage >= 0 || m.bag.clip >= 0.f ||
        !m.pendingSay.empty() || !g.audio.mixer()->speaking().empty())
        return;
    m.heartIn = std::max(0.f, m.heartIn - dt);
    if (m.heartIn > 0.f)
        return;
    const vf::game::SophHeartDef::Moment* now =
        vf::game::heartMoment(g.data, g.state, sophiaNeeds().clockHour, sophiaCool(), dist, m.idle);
    if (!now)
        return;
    spdlog::info("game: sophia's heart: '{}'", now->id);
    g.state.flags.insert("said:heart_" + now->id);
    m.heartIn = def.pause;
    m.talkIn = std::max(m.talkIn, 0.3f * def.pause);
    for (const std::string& id : now->says)
        sophiaSaysLine(id);
    if (!now->clip.empty() && m.order == "none" && !sophiaSeated()) {
        m.act = now->clip;
        m.actFor = now->seconds;
        m.actFace = now->hasFace ? now->face : glm::vec2(1e9f);
    }
    if (now->id == def.forgiven)
        sophiaNoteEvent("she has forgiven him for the storm");
    if (!now->does.empty())
        sophiaOrder(now->does);
    gameSave();
}

} // namespace app
} // namespace vf
