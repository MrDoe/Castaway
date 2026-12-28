// Sophia's day: in the morning she makes a plan (src/game/day_plan.*), tells him of it
// when they meet, asks him to help, and sets to work by herself when he does not.
#include "app/app.hpp"
#include "app/game/game_runtime.hpp"
#include "game/day_plan.hpp"

#include <algorithm>
#include <spdlog/spdlog.h>

namespace vf {
namespace app {
namespace {

constexpr float kTells = 8.f; // m: near enough to tell him of her day
constexpr float kHelps = 7.f; // m: he works with her
constexpr float kMishap = 0.3f; // so often something goes wrong at her work, and she laughs at herself

} // namespace

void App::sophiaPlanTick(const glm::vec3&, float dist, bool own)
{
    GameRuntime& g = m_game;
    if (!own || sophiaLying() || g.staging)
        return;
    const vf::game::SophNeedInput in = sophiaNeeds();
    if (vf::game::planDue(g.state, in)) {
        g.state.sophiaPlan = vf::game::makePlan(g.data, g.state, in);
        std::string all;
        for (const std::string& id : g.state.sophiaPlan.todo)
            all += " " + id;
        if (g.state.sophiaPlan.day >= 0)
            spdlog::info("game: sophia's plan for day {}:{}", g.state.nights, all.empty() ? " nothing" : all);
    }
    // it is on her mind when she sees him, before she sets to work
    if (!g.state.sophiaPlan.told && !g.state.sophiaPlan.todo.empty() && dist < kTells && !g.inTalk())
        g.mind.talkIn = std::min(g.mind.talkIn, 6.f);
}

// The instruction to tell him of her day, once; "" when there is nothing to tell.
std::string App::sophiaTellsPlan()
{
    GameRuntime& g = m_game;
    vf::game::SophPlan& plan = g.state.sophiaPlan;
    if (plan.told || plan.day != g.state.nights || plan.todo.empty() || sophiaCool())
        return {};
    plan.told = true;
    std::string s = " On your mind this time: what you mean to do today. Tell him of it in a sentence or two.";
    for (const std::string& id : plan.todo)
        for (const vf::game::SophActionDef& a : g.data.sophiaActions)
            if (a.id == id && a.withHim)
                return s + " Ask him whether he would help you with this: " + a.plan + ". You will do it by yourself if he does not.";
    return s;
}

// A piece of work is done.
void App::sophiaDidWork(const vf::game::SophActionDef& action)
{
    GameRuntime& g = m_game;
    const bool planned = vf::game::planDone(g.state.sophiaPlan, action.id);
    if (!action.mishaps.empty() && sophiaPaced() && sophiaRoll() < kMishap && !sophiaSore())
        g.mind.mishap = action.mishaps[size_t(g.rng()) % action.mishaps.size()];
    const std::string what = action.plan.empty() ? action.hint : action.plan;
    if (!planned && !action.withHim)
        return;
    const bool together = action.withHim && sophiaBesideHim(kHelps);
    spdlog::info("game: sophia has done '{}'{}", action.id, together ? ", he helped" : "");
    if (together) {
        sophiaRegardNote("helped", "(" + what + ")");
        g.state.her.spirit = std::min(1.f, g.state.her.spirit + 0.1f);
        sophiaNoteEvent("the two of you did this together: " + what);
    } else
        sophiaNoteEvent("you got this done by yourself: " + what);
}

} // namespace app
} // namespace vf
