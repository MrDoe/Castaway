#include "game/day_plan.hpp"

#include <algorithm>

namespace vf::game {
namespace {

constexpr float kMorning = 6.f, kLate = 16.f; // hours in which she makes a plan
constexpr float kWorn = 0.75f;                // tired as this she leaves the project for a day
constexpr float kLow = 0.3f;                  // of her spirits
constexpr float kWorthIt = 0.3f;              // the score from which a need goes into the plan
constexpr size_t kThings = 3;

const SophActionDef* action(const GameData& data, const std::string& id)
{
    for (const SophActionDef& a : data.sophiaActions)
        if (a.id == id)
            return &a;
    return nullptr;
}

std::string words(const GameData& data, const std::string& id)
{
    const SophActionDef* a = action(data, id);
    return !a ? id : a->plan.empty() ? a->hint : a->plan;
}

} // namespace

const SophActionDef* projectStep(const GameData& data, const GameState& state, const SophProjectDef& project)
{
    for (const std::string& id : project.steps)
        if (const SophActionDef* a = action(data, id); a && !state.has(a->sets))
            return sophiaActionAvailable(*a, data, state) ? a : nullptr;
    return nullptr;
}

const SophProjectDef* projectOf(const GameData& data, const std::string& id)
{
    for (const SophProjectDef& p : data.sophiaProjects)
        if (std::find(p.steps.begin(), p.steps.end(), id) != p.steps.end())
            return &p;
    return nullptr;
}

bool planDue(const GameState& state, const SophNeedInput& in)
{
    return state.sophiaPlan.day != state.nights && state.has("done:sophia_talk") && !in.night &&
           in.clockHour >= kMorning && in.clockHour < kLate;
}

SophPlan makePlan(const GameData& data, const GameState& state, const SophNeedInput& in)
{
    SophPlan plan;
    plan.day = state.nights;
    if (in.tired < kWorn && in.spirit > kLow)
        for (const SophProjectDef& p : data.sophiaProjects)
            if (const SophActionDef* a = projectStep(data, state, p)) {
                plan.todo.push_back(a->id);
                break;
            }
    SophNeedInput fresh = in; // (what she would do for want of anything else is no plan)
    fresh.idleSeconds = 0.f;
    for (const auto& [id, score] : scoreSophiaActions(data, state, fresh)) {
        const SophActionDef* a = action(data, id);
        if (plan.todo.size() >= kThings || score < kWorthIt)
            break;
        if (a && !a->condition.empty() && !projectOf(data, id))
            plan.todo.push_back(id);
    }
    if (plan.todo.empty() && (in.tired >= kWorn || in.spirit <= kLow))
        plan.day = -1; // comforted or rested she may still make one today
    return plan;
}

bool planDone(SophPlan& plan, const std::string& id)
{
    const auto at = std::find(plan.todo.begin(), plan.todo.end(), id);
    if (at == plan.todo.end())
        return false;
    plan.todo.erase(at);
    plan.done.push_back(id);
    return true;
}

std::string planWords(const GameData& data, const GameState& state)
{
    const SophPlan& plan = state.sophiaPlan;
    std::string s;
    const auto list = [&](const std::vector<std::string>& ids) {
        std::string all;
        for (const std::string& id : ids)
            all += (all.empty() ? "" : "; ") + words(data, id);
        return all;
    };
    if (plan.day == state.nights && !plan.todo.empty())
        s += " What you mean to do today: " + list(plan.todo) + ".";
    if (plan.day == state.nights && !plan.done.empty())
        s += " Done already today: " + list(plan.done) + ".";
    for (const SophProjectDef& p : data.sophiaProjects) {
        size_t have = 0;
        for (const std::string& id : p.steps)
            if (const SophActionDef* a = action(data, id))
                have += state.has(a->sets);
        if (have > 0 && have < p.steps.size())
            s += " Your own project goes on: " + p.what + " (" + std::to_string(have) + " of " +
                 std::to_string(p.steps.size()) + " " + p.parts + ").";
        else if (have > 0)
            s += " Your own project is finished, and you are proud of it: " + p.what + ".";
    }
    return s;
}

} // namespace vf::game
