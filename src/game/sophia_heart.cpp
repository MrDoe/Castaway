#include "game/sophia_heart.hpp"

#include "game/sophia_intent.hpp"
#include "game/sophia_regard.hpp"

#include <algorithm>

namespace vf {
namespace game {
namespace {

std::string saidFlag(const std::string& id) { return "said:heart_" + id; }

} // namespace

bool sophiaWhen(const SophWhen& when, const GameState& state, float hour, bool cool)
{
    const auto has = [&](const std::string& f) { return state.has(f); };
    return state.nights >= when.nightFrom && state.nights <= when.nightTo &&
           (when.cool < 0 || (when.cool == 1) == cool) &&
           (when.hours.empty() || inHoursWindow(when.hours, hour)) &&
           std::all_of(when.needs.begin(), when.needs.end(), has) &&
           std::none_of(when.unless.begin(), when.unless.end(), has);
}

std::string heartWords(const GameData& data, const GameState& state, float hour, bool cool)
{
    for (const SophHeartDef::Stage& s : data.sophiaHeart.stages)
        if (sophiaWhen(s.when, state, hour, cool))
            return s.you;
    return {};
}

const SophHeartDef::Moment* heartMoment(const GameData& data, const GameState& state, float hour, bool cool,
                                        float dist, float idle)
{
    for (const SophHeartDef::Moment& m : data.sophiaHeart.moments)
        if (!state.has(saidFlag(m.id)) && (dist <= m.near || (m.alone > 0.f && idle >= m.alone)) &&
            sophiaWhen(m.when, state, hour, cool))
            return &m;
    return nullptr;
}

bool grudgeBegins(const GameData& data, GameState& state)
{
    const SophHeartDef& def = data.sophiaHeart;
    const std::string& measure = data.sophiaChat.regard.coolMeasure;
    if (def.grudge.empty() || measure.empty() || !state.has(def.grudge) || state.has("felt:" + def.grudge))
        return false;
    state.flags.insert("felt:" + def.grudge);
    for (const std::string& f : def.amends) // (what was done before does not count)
        if (state.has(f))
            state.flags.insert("amends:" + f);
    float& level = state.regard.levels[measure];
    level = std::max(level, def.grudgeLevel);
    if (!def.excuseKind.empty()) {
        ++state.regard.counts[def.excuseKind];
        state.regard.notes.push_back({ def.excuseKind, "(the storm)", 0.f, state.clock });
    }
    return true;
}

std::vector<std::string> grudgeAmends(const GameData& data, GameState& state)
{
    std::vector<std::string> fresh;
    if (holdsGrudge(data, state) && state.has("felt:" + data.sophiaHeart.grudge))
        for (const std::string& f : data.sophiaHeart.amends)
            if (state.has(f) && state.flags.insert("amends:" + f).second)
                fresh.push_back(f);
    return fresh;
}

bool holdsGrudge(const GameData& data, const GameState& state)
{
    const SophHeartDef& def = data.sophiaHeart;
    return !def.grudge.empty() && state.has(def.grudge) && !state.has(saidFlag(def.forgiven));
}

size_t visitNext(const std::vector<SophStopDef>& visit, const std::set<std::string>& been,
                 const std::function<bool(const std::string&)>& doorOpen, const GameState& state, float hour, bool cool)
{
    for (size_t k = 0; k < visit.size(); ++k) {
        const SophStopDef& s = visit[k];
        if (sophiaWhen(s.when, state, hour, cool) &&
            !been.count(s.door) && doorOpen(s.door) == s.open)
            return k;
    }
    return visit.size();
}

} // namespace game
} // namespace vf
