#include "game/sophia_intent.hpp"
#include "game/sophia_consent.hpp"

#include "game/sense.hpp"
#include "game/day_plan.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace vf::game {
namespace {

std::string lower(std::string s)
{
    for (char& c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s)
{
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos)
        return {};
    const size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

void appendUtf8(std::string& out, unsigned cp)
{
    if (cp >= 0xD800 && cp < 0xE000)
        return; // half of a pictograph: the voice does without it
    if (cp < 0x80) {
        out += char(cp);
    } else if (cp < 0x800) {
        out += char(0xC0 | (cp >> 6));
        out += char(0x80 | (cp & 0x3F));
    } else {
        out += char(0xE0 | (cp >> 12));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    }
}

bool isOneOf(const std::vector<std::string>& list, const std::string& what)
{
    return std::find(list.begin(), list.end(), what) != list.end();
}

} // namespace

FieldRead readField(std::string_view obj, const char* key, std::string& out)
{
    const std::string quoted = std::string("\"") + key + "\"";
    out.clear();
    size_t at = obj.find(quoted);
    if (at == std::string_view::npos)
        return FieldRead::None;
    at = obj.find(':', at + quoted.size());
    if (at == std::string_view::npos)
        return FieldRead::None;
    at = obj.find_first_not_of(" \t\r\n", at + 1);
    if (at == std::string_view::npos || obj[at] != '"')
        return FieldRead::None;
    for (size_t i = at + 1; i < obj.size(); ++i) {
        const char c = obj[i];
        if (c == '"')
            return FieldRead::Closed;
        if (c != '\\') {
            out += c;
            continue;
        }
        if (++i >= obj.size())
            break;
        if (obj[i] == 'n' || obj[i] == 't' || obj[i] == 'r') {
            out += ' ';
        } else if (obj[i] == 'u') {
            if (i + 4 >= obj.size())
                break; // the rest of it is still to come
            unsigned cp = 0;
            for (int k = 0; k < 4; ++k) {
                const char h = char(std::tolower(static_cast<unsigned char>(obj[++i])));
                cp = cp * 16 + unsigned(h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= '0' && h <= '9' ? h - '0' : 0);
            }
            appendUtf8(out, cp);
        } else {
            out += obj[i];
        }
    }
    return FieldRead::Open;
}

SophReply readSophiaFields(std::string_view obj, const std::vector<std::string>& known,
                           const std::vector<std::string>& feelings)
{
    SophReply r;
    std::string v;
    const auto read = [&](const char* key) {
        const bool there = readField(obj, key, v) == FieldRead::Closed;
        v = lower(trim(v));
        return there;
    };
    if (read("action") && isOneOf(known, v))
        r.action = v;
    if (read("feel") && isOneOf(feelings, v))
        r.feel = v;
    if (read("he"))
        r.he = v;
    return r;
}

SophReply parseSophiaReply(const std::string& text, const std::vector<std::string>& known,
                           const std::vector<std::string>& feelings)
{
    SophReply r;
    size_t open = text.find('{');
    if (std::string any; open == std::string::npos &&
                         (readField(text, "say", any) != FieldRead::None ||
                          readField(text, "action", any) != FieldRead::None))
        open = 0; // the brace forgotten: it is an object all the same
    const size_t close = text.rfind('}');
    std::string say;
    bool structured = false;
    if (open != std::string::npos) {
        const std::string_view obj =
            std::string_view(text).substr(open, close != std::string::npos && close > open
                                                    ? close - open + 1
                                                    : std::string_view::npos);
        std::string any;
        const bool hasSay = readField(obj, "say", say) == FieldRead::Closed;
        structured = hasSay || readField(obj, "action", any) == FieldRead::Closed;
        if (!hasSay)
            say.clear();
        r = readSophiaFields(obj, known, feelings);
    }
    r.say = trim(structured ? say : text);
    if (!structured && open != std::string::npos)
        r.say = trim(text.substr(0, open)); // a broken object is never spoken
    if (r.say.rfind("Sophia:", 0) == 0)
        r.say = trim(r.say.substr(7));
    return r;
}

std::string sophiaActionFromRequest(const std::string& text,
                                    const std::vector<SophPhrase>& words)
{
    const std::string t = lower(text);
    for (const SophPhrase& w : words)
        for (const std::string& p : w.phrases)
            for (size_t at = p.empty() ? std::string::npos : t.find(p); at != std::string::npos; at = t.find(p, at + 1))
                if (!forbids(t, at))
                    return w.action;
    return "none";
}

ChatWords splitChatWords(const std::string& text)
{
    ChatWords w;
    bool deed = false;
    std::string part;
    const auto flush = [&] {
        part = trim(part);
        std::string& to = deed ? w.done : w.said;
        if (!part.empty())
            to += (to.empty() ? "" : deed ? "; " : " ") + part;
        part.clear();
    };
    for (const char c : text) {
        if (c != '*') {
            part += c;
            continue;
        }
        flush();
        deed = !deed; // (left open, the deed runs to the end)
    }
    flush();
    return w;
}

bool sophiaConditionKnown(const std::string& condition)
{
    return condition.empty() || condition == "water" || condition == "food" ||
           condition == "fire_low" || condition == "wood_low" || condition == "stones" ||
           condition == "milk" || condition == "build";
}

bool sophiaActionAvailable(const SophActionDef& action, const GameData& data,
                           const GameState& state)
{
    for (const std::string& n : action.needs)
        if (!needMet(state, action.id, n))
            return false;
    for (const std::string& n : action.unless)
        if (state.has(n))
            return false;
    const std::string& c = action.condition;
    if (c.empty())
        return true;
    if (c == "stones")
        return state.has("done:wellsite") && !state.has("done:well") && !state.has("done:stones");
    if (c == "water" && data.rain.enabled)
        return state.has("item:bottle") && !state.bottleFull && state.waterThere(data);
    if (c == "water")
        return (state.has("item:bottle") && !state.bottleFull) || state.thirst < 0.75f;
    if (c == "food")
        return state.hunger < 0.8f && state.bites(data) < 2; // (else he has only to eat them)
    if (c == "fire_low")
        return state.fireBurns() && data.fire.enabled && data.fire.burnMinutes > 0.f &&
               state.fireLeft < 0.5f * 60.f * data.fire.burnMinutes;
    if (c == "wood_low")
        return state.wood < data.chop.need;
    if (c == "build")
        return data.outhouse.enabled && state.hasPit && state.houseLogs < int(data.outhouse.stages.size()) &&
               std::all_of(data.outhouse.needs.begin(), data.outhouse.needs.end(), [&](const std::string& f) { return state.has(f); }) &&
               looseLogs(data.felling, state.felled) > 0;
    if (c == "milk")
        return milkThere(data.animals, state.animals, state.hoursLived());
    return false;
}

std::string episodeDigest(const std::vector<SophEpisode>& episodes, size_t charCap)
{
    std::string s;
    for (size_t i = episodes.size(); i-- > 0;) { // newest first
        const SophEpisode& e = episodes[i];
        const int mins = int(e.age) / 60;
        std::string item = e.text + (mins >= 2 ? " (" + std::to_string(mins) + " min ago)"
                                               : "");
        const size_t join = s.empty() ? 0 : 2;
        if (s.size() + join + item.size() > charCap) {
            if (s.empty() && charCap > 1)
                s = item.substr(0, charCap); // the newest survives, cut short
            break;
        }
        if (join)
            s += "; ";
        s += item;
    }
    return s;
}

bool inHoursWindow(const std::vector<std::pair<float, float>>& hours, float hour)
{
    if (hours.empty())
        return false;
    const float h = std::fmod(std::fmod(hour, 24.f) + 24.f, 24.f);
    for (const auto& [lo, hi] : hours)
        if (hi >= lo ? (h >= lo && h < hi) : (h >= lo || h < hi))
            return true;
    return false;
}

void advanceSophiaBody(SophiaBody& her, const SophBodyDef& def, const SophAround& at, float dt)
{
    if (!def.enabled || !(dt > 0.f))
        return;
    const float settles = at.fire ? 1.f
                                  : std::max(0.f, (at.night ? def.nightWarmth : def.dayWarmth) -
                                                      (at.wet ? def.wetChill : 0.f));
    const float slow = at.fire ? 40.f : 60.f * def.coolMinutes;
    her.warmth = std::clamp(settles + (her.warmth - settles) * std::exp(-dt / slow), 0.f, 1.f);
    her.tired = std::clamp(her.tired + (at.seated ? -dt / (60.f * def.sitMinutes)
                                                  : at.effort * dt / (60.f * def.tireMinutes)),
                           0.f, 1.f);
    her.fed = std::clamp(her.fed - dt / (60.f * def.foodMinutes), 0.f, 1.f);
    her.water = std::clamp(her.water - dt / (60.f * def.waterMinutes), 0.f, 1.f);
    // in the dark with neither him nor a fire, or in real want, she loses heart
    const bool gloom = (at.night && at.alone && !at.fire) ||
                       std::min({ her.warmth, her.fed, her.water }) < 0.08f;
    her.spirit = std::clamp(her.spirit + (gloom ? -dt / (60.f * def.gloomMinutes)
                                                : dt / (60.f * def.cheerMinutes)),
                            0.f, 1.f);
}

float sophiaTired(const SophBodyDef& def, const SophiaBody& her, float hour)
{
    float sleepy = 0.f;
    for (size_t i = 0; i < def.sleepy.size(); ++i) {
        const auto& [at, much] = def.sleepy[i];
        if (hour < at) {
            if (i > 0)
                sleepy += (much - sleepy) * (hour - def.sleepy[i - 1].first) / (at - def.sleepy[i - 1].first);
            else
                sleepy = much;
            break;
        }
        sleepy = much;
    }
    return std::clamp(her.tired + sleepy, 0.f, 1.f);
}

bool sophiaSleeps(SophiaBody& her, const SophBodyDef& def, float hours)
{
    her.tired = std::max(0.f, her.tired - std::max(hours, 0.f) / def.sleepHours);
    return def.enabled && her.tired > def.lieIn;
}

float sophiaState(const SophBodyDef& def, const SophNeedInput& in, const std::string& state)
{
    const auto it = def.states.find(state);
    if (!def.enabled || it == def.states.end())
        return 0.f;
    const float level = state == "cold"     ? in.warmth
                        : state == "tired"  ? 1.f - in.tired
                        : state == "hungry" ? in.fed
                        : state == "desperate" ? in.spirit
                                            : in.water;
    return std::clamp(1.f - level / it->second.below, 0.f, 1.f);
}

std::string sophiaWorst(const SophBodyDef& def, const SophNeedInput& in)
{
    std::string worst;
    float most = 0.f;
    for (const auto& [id, s] : def.states)
        if (const float u = sophiaState(def, in, id); u > most) {
            most = u;
            worst = id;
        }
    return worst;
}

const SophActionDef* sophiaEase(const GameData& data, const GameState& state,
                                const SophNeedInput& in, const std::string& need)
{
    const SophActionDef* best = nullptr;
    float nearest = 1e9f;
    for (const SophActionDef& a : data.sophiaActions) {
        const auto e = a.eases.find(need);
        if (e == a.eases.end() || (!e->second.empty() && !state.has(e->second)) ||
            !sophiaActionAvailable(a, data, state) || !sophiaUnwilling(a, in).empty())
            continue;
        const float way = a.here ? 0.f : glm::length(a.spot - in.her);
        if (way < nearest) {
            nearest = way;
            best = &a;
        }
    }
    return best;
}

Thirst sophiaThirst(const GameData& data, const GameState& state, float askedAgo)
{
    if (state.bottleHers() && state.bottleFull)
        return Thirst::Bottle;
    const bool byHand = data.rain.enabled && state.rainLeft(data) > 0;
    const bool there = state.waterThere(data) && !state.has("rain:last"); // (that one she leaves to him)
    if (!state.hasBottle())
        return there && (state.bottleHers() || byHand || !data.rain.enabled) ? Thirst::Barrel : Thirst::Nothing;
    if (askedAgo > kAskAgain)
        return Thirst::Asks;
    return askedAgo > kAskPatience && there && byHand ? Thirst::Barrel : Thirst::Waits;
}

bool sophiaFillsBottle(const GameData& data, const GameState& state)
{
    return state.bottleHers() && !state.bottleFull && state.waterThere(data) && !state.has("rain:last");
}

bool sophiaLaidStones(const SophActionDef& action, GameState& state)
{
    for (int k = 1; k <= action.trips; ++k)
        if (state.flags.insert(action.sets + "." + std::to_string(k)).second)
            return k < action.trips;
    return false;
}

bool sophiaNeedsBottle(const SophActionDef& action, const GameData& data, const GameState& state)
{
    return action.water || (action.eases.count("thirsty") && !action.here && data.rain.enabled &&
                            state.rainLeft(data) < 1);
}

std::string sophiaUnwilling(const SophActionDef& action, const SophNeedInput& in)
{
    const auto says = [&](const char* reason, bool holds) {
        return holds && action.refuse.count(reason) != 0;
    };
    if (says("hurt", in.cool))
        return "hurt";
    if (action.dive) { // (a dive in the dark is no matter of liking him)
        if (says("night", in.night || in.clockHour < 5.5f || in.clockHour >= 20.f))
            return "night";
        if (says("cold", in.warmth < 0.15f))
            return "cold";
        if (says("tired", in.tired > 0.75f))
            return "tired";
        if (says("hungry", in.fed < 0.3f || in.water < 0.3f))
            return "hungry";
    }
    if (in.willing)
        return {};
    if (says("night", in.night || in.clockHour < 5.5f || in.clockHour >= 20.f))
        return "night";
    if (says("again", std::find(in.notYet.begin(), in.notYet.end(), action.id) != in.notYet.end()))
        return "again";
    if (says("cold", in.warmth < 0.15f))
        return "cold";
    if (says("tired", in.tired > 0.75f))
        return "tired";
    if (says("mood", in.warmth < 0.35f || in.tired > 0.5f || in.fed < 0.3f || in.water < 0.3f))
        return "mood";
    return {};
}

bool aboutFire(const GameData& data, const std::string& words)
{
    std::string low = words;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return std::any_of(data.fire.about.begin(), data.fire.about.end(), [&](const std::string& w) { return low.find(w) != std::string::npos; });
}

std::string sophiaNotYet(const SophActionDef& action, const GameState& state, const GameData* data)
{
    for (const std::string& n : action.needs)
        if (!needMet(state, action.id, n)) {
            auto it = action.refuse.find(n);
            if (it == action.refuse.end() && action.instead.empty())
                it = action.refuse.find("needs");
            return it != action.refuse.end() ? it->second : std::string();
        }
    for (const std::string& n : action.unless) // (only where she has a word for it)
        if (const auto it = action.refuse.find(n); it != action.refuse.end() && state.has(n))
            return it->second;
    if (const auto it = action.refuse.find(action.condition);
        data && !action.condition.empty() && it != action.refuse.end() && !sophiaActionAvailable(action, *data, state))
        return it->second;
    return {};
}

bool sophiaPersuadable(const SophActionDef& action, const GameState& state, const std::string& reason, bool good)
{
    return std::find(action.persuade.begin(), action.persuade.end(), reason) != action.persuade.end() &&
           (good || std::all_of(action.persuadeNeeds.begin(), action.persuadeNeeds.end(),
                       [&](const std::string& f) { return state.has(f); }));
}

std::vector<std::pair<std::string, float>>
scoreSophiaActions(const GameData& data, const GameState& state, const SophNeedInput& in)
{
    std::vector<std::pair<std::string, float>> out;
    for (const SophActionDef& a : data.sophiaActions) {
        if (!a.hasSpot || !sophiaActionAvailable(a, data, state) ||
            (a.condition == "fire_low" && !state.fireMatters(data)) ||
            std::find(in.notYet.begin(), in.notYet.end(), a.id) != in.notYet.end() ||
            !sophiaUnwilling(a, in).empty() ||
            // (his axe, or the bottle he has, she takes only when he asks her for something with it)
            (!a.uses.empty() && state.has("item:" + a.uses)) ||
            (state.hasBottle() && sophiaNeedsBottle(a, data, state)))
            continue;
        // the urgency of the need this action answers
        float u = 0.f;
        const std::string& c = a.condition;
        if (c == "fire_low" && in.fireLeftFrac >= 0.f)
            u = std::clamp(1.f - in.fireLeftFrac, 0.5f, 1.f);
        else if (c == "stones" || c == "build")
            u = 0.6f;
        else if (c == "milk") // (it is there every morning, and good for both)
            u = std::clamp(1.2f - std::min(in.thirst, in.hunger), 0.5f, 1.f);
        // a step of her own project: on the day it is planned for, and only then
        const bool planned = std::find(state.sophiaPlan.todo.begin(), state.sophiaPlan.todo.end(), a.id) !=
                                 state.sophiaPlan.todo.end() && state.sophiaPlan.day == state.nights;
        if (projectOf(data, a.id)) {
            if (!planned)
                continue;
            u = 0.65f;
        }
        else if (c == "wood_low")
            u = std::clamp(1.f - in.woodFrac, 0.f, 1.f);
        else if (c == "water")
            u = a.water && sophiaFillsBottle(data, state) ? 1.f : std::clamp(1.f - in.thirst, 0.f, 1.f);
        else if (c == "food")
            u = std::clamp(1.f - in.hunger, 0.f, 1.f);
        if (!c.empty())
            u *= std::max(0.f, a.drive);
        // for want of something to do: an idle pull toward a place she likes
        if (a.idleOk && in.idleSeconds > 60.f)
            u = std::max(u, std::min(0.6f, a.drive * (0.1f + (in.idleSeconds - 60.f) / 250.f)));
        // her own body: a hungry woman wants the food errand, a cold one the fire
        if (in.fed < 0.3f && c == "food")
            u += 0.3f;
        if (in.warmth < 0.35f && c == "fire_low")
            u += 0.25f;
        if (in.tired > 0.75f && in.night && a.gotoSpot)
            u -= 0.2f; // too tired to wander; company and rest beat a walk
        float score = planned && u > 0.f ? u + 0.1f : u; // (what she has set her mind on goes first)
        // the schedule: in her hours for it, and not out in the dark for nothing
        if (!a.hours.empty())
            score += inHoursWindow(a.hours, in.clockHour) ? 0.35f : -0.45f;
        // she keeps hours like a person: night dampens everything, wandering most
        if (in.night)
            score -= a.gotoSpot ? 0.3f : 0.25f;
        // the walk she is about to make
        if (!a.here)
            score -= std::min(0.4f, glm::length(a.spot - in.her) * 0.004f);
        out.emplace_back(a.id, score);
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const std::pair<std::string, float>& x,
                        const std::pair<std::string, float>& y) {
                         return x.second > y.second;
                     });
    return out;
}

std::string sophiaCompass(const glm::vec2& from, const glm::vec2& to)
{
    const glm::vec2 d = to - from;
    if (glm::length(d) < 0.5f)
        return "right beside";
    // +x east, +z south, as the sun runs: 0 degrees = east, 90 = south
    float deg = std::atan2(d.y, d.x) * 180.f / 3.14159265f;
    if (deg < 0.f)
        deg += 360.f;
    static const char* const names[8] = { "east", "south-east", "south", "south-west",
                                          "west", "north-west", "north", "north-east" };
    return names[int((deg + 22.5f) / 45.f) % 8];
}

std::string sophiaNearestPlace(const GameData& data, const glm::vec2& her, float& dist)
{
    dist = 1e9f;
    std::string best;
    for (const SophActionDef& a : data.sophiaActions) {
        if (!a.gotoSpot || !a.hasSpot || a.label.empty())
            continue;
        const float d = glm::length(a.spot - her);
        if (d < dist) {
            dist = d;
            best = a.label;
        }
    }
    if (best.empty())
        dist = 0.f;
    return best;
}

} // namespace vf::game
