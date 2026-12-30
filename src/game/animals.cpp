#include "game/animals.hpp"

#include <algorithm>

namespace vf::game {

const AnimalDef* AnimalsDef::find(const std::string& layer) const
{
    const auto it = std::find_if(all.begin(), all.end(), [&](const AnimalDef& a) { return a.layer == layer; });
    return it == all.end() ? nullptr : &*it;
}

namespace {

bool growTame(AnimalBond& b, float by) // true when that made it so
{
    const bool was = b.tame();
    b.trust = std::min(1.f, b.trust + by);
    return !was && b.tame();
}

} // namespace

Petted strokeAnimal(const AnimalsDef& def, AnimalBond& b, float now)
{
    if (b.trust < def.shy)
        return Petted::Shies;
    if (now - b.strokedAt < def.strokeHours)
        return Petted::Likes;
    b.strokedAt = now;
    return growTame(b, def.perStroke) ? Petted::GrewTame : Petted::Likes;
}

bool takesHay(const AnimalsDef& def, const AnimalBond& b, float now) { return now - b.fedAt >= def.hungryHours; }

bool feedAnimal(const AnimalsDef& def, AnimalBond& b, float now)
{
    b.fedAt = now;
    return growTame(b, def.perHay);
}

bool wooAnimal(const AnimalsDef& def, AnimalBond& b, float dt)
{
    const bool was = b.knowsHer();
    b.hers = std::min(1.f, b.hers + dt / std::max(def.wooSeconds, 0.1f));
    return !was && b.knowsHer();
}

bool givesMilk(const AnimalsDef& def, const AnimalDef& a, const AnimalBond& b, float now)
{
    return a.milk && now - b.milkedAt >= def.milkHours;
}

bool milkThere(const AnimalsDef& def, const std::map<std::string, AnimalBond>& known, float now)
{
    return std::any_of(def.all.begin(), def.all.end(), [&](const AnimalDef& a) {
        const auto b = known.find(a.layer);
        return givesMilk(def, a, b == known.end() ? AnimalBond {} : b->second, now);
    });
}

void youngAdvance(Young& y, const AnimalsDef& def, float off, bool free, float dt, float rnd)
{
    constexpr float kWay = 25.f, kThere = 0.12f; // s it tries to get to her; m
    y.left -= dt;
    if (y.is == Young::Is::Comes && free && off < kThere)
        y = { Young::Is::Drinks, def.drinkSeconds, y.side };
    else if (y.is == Young::Is::Roams && y.left <= 0.f && free)
        y = { Young::Is::Comes, kWay, y.side };
    else if (y.is == Young::Is::Roams)
        y.left = std::max(y.left, 0.f);
    else if (y.left <= 0.f || !free)
        y = { Young::Is::Roams, def.drinkEvery * (0.5f + rnd), y.side };
}

glm::vec2 youngWay(glm::vec2 is, glm::vec2 goal, float side)
{
    constexpr float kOut = 0.95f, kClear = 0.55f, kNear = 0.6f; // m from her middle; m
    if (glm::distance(is, goal) < kNear)
        return goal;
    if (is.x * side < kClear)
        return { kOut * side, is.y };
    return std::abs(is.y - goal.y) < kNear ? goal : glm::vec2(kOut * side, goal.y);
}

const AnimalsDef::Lesson::Step* MilkLesson::now(const AnimalsDef::Lesson& def) const
{
    return is == Is::Shows && size_t(step) < def.steps.size() ? &def.steps[size_t(step)] : nullptr;
}

bool MilkLesson::over(const AnimalsDef::Lesson& def) const
{
    return (is == Is::Ends || is == Is::Left) && t >= def.last && quiet > 0.f;
}

std::string lessonAdvance(MilkLesson& l, const AnimalsDef::Lesson& def, float away, bool speaks, bool tries, float dt)
{
    using Is = MilkLesson::Is;
    constexpr float kBreath = 0.6f, kGone = 2.f; // s between two lines; of `near`
    const auto to = [&](Is is) { l.is = is, l.t = l.quiet = 0.f; };
    if (l.is == Is::Waits) {
        if (away > def.near || speaks || def.steps.empty())
            return {};
        to(Is::Shows);
        l.step = 0;
        return def.steps.front().line;
    }
    l.t += dt;
    l.quiet = speaks ? 0.f : l.quiet + dt;
    if ((l.is == Is::Shows || l.is == Is::His) && away > kGone * def.near)
        to(Is::Left);
    else if (l.is == Is::Shows && l.t >= l.now(def)->seconds && l.quiet >= kBreath) {
        l.t = l.quiet = 0.f;
        if (size_t(++l.step) < def.steps.size())
            return def.steps[size_t(l.step)].line;
        to(Is::His);
    } else if (l.is == Is::His) {
        if (tries)
            l.step = -1; // (he has)
        else if (l.step < 0 || l.t >= def.hisSeconds) {
            const bool has = l.step < 0;
            to(Is::Ends);
            return has ? def.done : def.shy;
        }
    }
    return {};
}

bool strayFollows(const AnimalBond& b, int hay) { return hay > 0 || b.tame(); }

std::string aboutAnimal(const std::string& words, const AnimalDef& a)
{
    std::string out = words;
    if (const size_t at = out.find("{}"); at != std::string::npos)
        out.replace(at, 2, a.name);
    return out;
}

} // namespace vf::game
