#include "game/sophia_knows.hpp"

#include <algorithm>
#include <cctype>

namespace vf::game {

namespace {

bool holdsAny(const std::string& low, const std::vector<std::string>& words)
{
    return std::any_of(words.begin(), words.end(),
                       [&](const std::string& w) { return low.find(w) != std::string::npos; });
}

bool hasAny(const GameState& state, const std::vector<std::string>& flags)
{
    return std::any_of(flags.begin(), flags.end(), [&](const std::string& f) { return state.has(f); });
}

} // namespace

std::string unseenFlag(const std::string& flag) { return "unseen:" + flag; }

std::string storyWords(const GameData& data, const GameState& state)
{
    std::string s;
    for (const SophStoryDef& e : data.sophiaStory)
        if (state.has(e.flag) && !hasAny(state, e.unless))
            s += " " + (state.has(unseenFlag(e.flag)) ? e.unseen : e.text);
    return s;
}

bool topicOpen(const GameData& data, const GameState& state, const SophTopicDef& topic)
{
    const InteractDef* it = data.interactable(topic.id);
    return it && !topic.about.empty() && !state.has("done:" + topic.id) &&
           std::all_of(it->needs.begin(), it->needs.end(),
                       [&](const std::string& f) { return state.has(f); }) &&
           !hasAny(state, it->unless);
}

std::string topicNotes(const GameData& data, const GameState& state)
{
    for (const SophTopicDef& t : data.sophiaTopics) {
        if (!topicOpen(data, state, t))
            continue;
        const InteractDef& scene = *data.interactable(t.id);
        std::string tell = t.tell.empty() ? scene.tells.facts : t.tell;
        if (tell.empty())
            for (const Effect& e : scene.effects)
                if (e.kind == Effect::Kind::Message)
                    tell += (tell.empty() ? "" : " ") + e.arg;
        return tell.empty() ? "" : " Not talked about yet; bring it up in your own words once it fits: " + tell.substr(0, 500);
    }
    return {};
}

bool topicTold(const SophTopicDef& topic, const std::string& said, bool his)
{
    std::string low = said;
    for (char& c : low)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return holdsAny(low, topic.about) && (topic.his.empty() || (his && holdsAny(low, topic.his)));
}

} // namespace vf::game
