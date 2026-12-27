// Sophia shows him a place the first time the two of them are there (game.json
// sophia.tours): she goes ahead to each stop, waits for him there, and says her
// line looking at it. Once shown, the flag "tour:<id>" keeps it to that one time.
#include "app/app.hpp"

#include <algorithm>
#include <cmath>

namespace vf {
namespace app {
namespace {

using Behaviour = vf::voxel::MicroBehaviour;

constexpr float kTourPatience = 90.f; // s she waits at a stop before she lets it be
constexpr float kTourInSight = 3.5f; // this near a stop she can speak of it, and
constexpr float kTourHeldUp = 2.5f;  // does when she has not got on for so long
constexpr float kTourAgain = 60.f;    // s until she tries it again after that

bool holds(const vf::game::GameState& state, const std::vector<std::string>& needs,
           const std::vector<std::string>& unless)
{
    return std::all_of(needs.begin(), needs.end(),
                       [&](const std::string& f) { return state.has(f); }) &&
           std::none_of(unless.begin(), unless.end(),
                        [&](const std::string& f) { return state.has(f); });
}

} // namespace

// Are they both there, and is she free to show it?
void App::sophiaTourTick(float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    m.tourIn = std::max(0.f, m.tourIn - dt);
    if (m.tour >= 0 || m.tourIn > 0.f || g.sitting || g.inTalk() || g.staging || g.sophiaBrings() ||
        !g.state.has("done:sophia_talk") ||
        (m.order != "none" && m.order != "come" && m.order != "follow"))
        return;
    const Behaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    const vf::voxel::MicroOccluder& oc = m_microOccluders[size_t(m_sophiaMicro)];
    glm::vec3 her = 0.5f * (oc.aabbMin + oc.aabbMax) + b.renderOffset();
    her.y = b.pivot.y + b.renderOffset().y;
    for (size_t k = 0; k < g.data.sophiaTours.size(); ++k) {
        const vf::game::SophTourDef& t = g.data.sophiaTours[k];
        const auto in = [&](const glm::vec3& p) {
            return glm::all(glm::greaterThanEqual(p, t.min)) && glm::all(glm::lessThanEqual(p, t.max));
        };
        if (g.state.has("tour:" + t.id) || !holds(g.state, t.needs, t.unless) || !in(her) ||
            !in(g.player.pos))
            continue;
        const bool followed = m.order == "follow";
        m.order = "tour";
        m.tour = int(k);
        m.tourStop = 0;
        m.tourFor = -1.f;
        m.tourThen = followed ? "follow" : "";
        m.best = 1e9f;
        m.lost = 0.f;
        m.attention = 0.f;
        sophiaForgetWay();
        spdlog::info("game: sophia shows him '{}'", t.id);
        sophiaNoteEvent("she is showing him " + (t.label.empty() ? t.id : t.label));
        return;
    }
}

// Her feet while she shows him round. False once it is over.
bool App::sophiaTourSteer(size_t i, Behaviour& b, float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const auto over = [&](bool shown) {
        const vf::game::SophTourDef* t = m.tour >= 0 && size_t(m.tour) < g.data.sophiaTours.size()
                                             ? &g.data.sophiaTours[size_t(m.tour)]
                                             : nullptr;
        const std::string then = m.tourThen;
        m.tour = -1;
        m.tourIn = kTourAgain;
        if (shown && t) {
            g.state.flags.insert("tour:" + t->id);
            gameSave();
        }
        if (t)
            spdlog::info("game: sophia {} '{}'", shown ? "has shown him" : "gives up showing", t->id);
        if (!then.empty())
            sophiaOrder(then);
        return false;
    };
    if (m.tour < 0 || size_t(m.tour) >= g.data.sophiaTours.size())
        return over(false);
    const vf::game::SophTourDef& t = g.data.sophiaTours[size_t(m.tour)];
    while (m.tourStop < t.stops.size() && m.tourFor < 0.f &&
           !holds(g.state, t.stops[m.tourStop].needs, t.stops[m.tourStop].unless))
        ++m.tourStop; // nothing to say about this one any more
    if (m.tourStop >= t.stops.size())
        return over(true);
    const vf::game::SophTourDef::Stop& stop = t.stops[m.tourStop];
    const vf::voxel::MicroOccluder& oc = m_microOccluders[i];
    const glm::vec3 centre = 0.5f * (oc.aabbMin + oc.aabbMax) + b.offset;
    const glm::vec2 here(centre.x, centre.z);
    const float feetY = b.pivot.y + b.renderOffset().y;
    if (m.tourFor < 0.f) { // on the way: straight there, she knows where she is going
        const glm::vec2 spot(stop.spot.x, stop.spot.z);
        if (glm::distance(here, m.tourAt) > 0.25f) {
            m.tourAt = here;
            m.tourWait = 0.f;
        } else
            m.tourWait += dt;
        // in the same room she can speak of it from where she is: he may well
        // stand in the only way there
        const bool inSight =
            glm::distance(here, spot) < kTourInSight && std::abs(feetY - stop.spot.y) < 0.8f;
        const bool ended = sophiaWalkTo(i, b, dt, spot, 0.35f, true, stop.spot.y);
        if (ended || (inSight && m.tourWait > kTourHeldUp)) {
            if (!inSight)
                return over(false); // that was as near as she could get
            m.tourFor = 0.f;
            m.tourWait = 0.f;
            m.tourSaid = false;
            spdlog::info("game: sophia is at stop {} of '{}'", m.tourStop + 1, t.id);
        } else if (m.lost > 40.f)
            return over(false);
        return true;
    }
    b.command = Behaviour::Command::Stop;
    const glm::vec2 him(g.player.pos.x, g.player.pos.z);
    // she looks at what she means, and round to him for the end of it
    const glm::vec2 to = (m.tourSaid && m.tourFor > 0.55f * stop.hold ? him : stop.face) - here;
    if (glm::length(to) > 1e-3f) {
        b.hasHeadingTarget = true;
        b.headingTarget = std::atan2(to.x, to.y);
    }
    m.tourFor += dt;
    if (!m.tourSaid) {
        m.tourWait += dt;
        if (glm::distance(here, him) < stop.near && std::abs(feetY - g.player.pos.y) < 1.2f) {
            if (m.tourFor > 0.7f && g.audio.mixer()->speaking().empty()) {
                sophiaMeans(stop.line);
                m.tourSaid = true;
                m.tourFor = 0.f;
            }
        } else if (m.tourWait > kTourPatience)
            return over(false); // he is not coming: another time
        return true;
    }
    if (m.tourFor > stop.hold) {
        ++m.tourStop;
        m.tourFor = -1.f;
        m.best = 1e9f;
        m.lost = 0.f;
        sophiaForgetWay();
    }
    return true;
}

} // namespace app
} // namespace vf
