#pragma once
// The animals of the island (game.json "animals"): stroked and fed from the hand they grow
// tame, and a tame one with young can be milked, which is Sophia's work. Pure rules, tested without a world.
#include <glm/glm.hpp>

#include <array>
#include <map>
#include <string>
#include <vector>

namespace vf::game {

struct AnimalDef {
    std::string layer, name; // the micro layer that walks about; "the goat"
    bool milk = false;
    std::string of {};       // a young one: the layer of its mother
    glm::vec2 udder { 0.f }; // who has milk: its teats, m over the ground and ahead of the hind legs
};

// What her hands do while she explains it: one on its flank, both still round the teats, a slow pull, the work itself, nothing.
inline constexpr std::array<const char*, 5> kMilkHands { "flank", "ring", "slow", "milk", "off" };

struct AnimalsDef {
    bool enabled = false;
    std::vector<AnimalDef> all;
    glm::vec3 hay { 0.f };       // the heap he takes it from
    float hayRadius = 1.f;
    int carry = 4;               // handfuls
    float perHay = 0.25f, perStroke = 0.1f; // trust: 1 is tame
    float shy = 0.2f;            // below this it will not be touched
    float strokeHours = 1.f;     // until stroking it counts again
    float hungryHours = 2.f;     // until it takes hay again
    float milkHours = 16.f;      // until one has milk again
    float milkWater = 0.6f, milkFood = 0.2f; // what a share of it does for each of them
    std::vector<std::string> milkNeeds;
    std::string milkAction;      // the action of Sophia's that is the milking
    float drinkEvery = 90.f, drinkSeconds = 14.f; // s between a young one's meals, and how long one takes
    float drinkBow = 0.42f;      // how far it bends its head for it: 1 is down in the grass
    // one that does not know Sophia yet: before she milks it she wins it over, with a carrot and a hand on its side
    float wooSeconds = 12.f;
    std::vector<std::string> wooLines; // "audio" "lines", one of them as she begins
    std::string wooDone;
    std::string hayHeld;         // the model of the wisp in his hand
    // what is said: "{}" is the animal's name
    std::string takeHay, hayTaken, hayFull, stroke, stroked, shies, feed, fed, sated, tame, milk, milked, dry, milkMissing, milkAlone;

    // Once one of them strays into the wood, and he leads it home (flags stray:gone, stray:found, done:stray, stray:told).
    struct Stray {
        std::string layer;             // "": none does
        glm::vec3 at { 0.f };          // where it stands meanwhile
        glm::vec2 home { 0.f };        // the others' meadow (x, z)
        float radius = 5.f;            // home again so near to its middle
        int nights = 2;                // slept through, before it can happen
        std::vector<std::string> after; // flags that must be set first
        std::string asks, found, needs, back, thanks; // Sophia's, his, his without hay, his, Sophia's
    } stray;

    // The first time she milks one with him beside her, she shows him how it is done.
    struct Lesson {
        struct Step {
            std::string line;      // "audio" "lines"
            std::string hands;     // one of kMilkHands
            bool toHim = false;    // she looks at him, not at what they do
            float seconds = 3.f;   // at least so long (to read it, without a voice)
        };
        std::vector<Step> steps;   // none: no lesson
        std::string flag;          // set once he has had it
        float near = 3.5f;         // m
        float hisSeconds = 14.f;   // she waits for him to try it
        float last = 5.f;          // s she milks on afterwards
        std::string done, shy;     // her lines after his try, and if he would rather not
        std::string attempt, tried; // the prompt, and what comes of it
        std::string alone;         // milkAlone, once he has had the lesson
    } lesson;

    const AnimalDef* find(const std::string& layer) const;
};

// What one animal thinks of him (saved). The times are GameState::hoursLived.
struct AnimalBond {
    float trust = 0.f;
    float strokedAt = -1e6f, fedAt = -1e6f, milkedAt = -1e6f;
    float hers = 0.f; // its trust in Sophia
    bool knowsHer() const { return hers >= 0.999f; }
    bool tame() const { return trust >= 0.999f; }
};

enum class Petted { Shies, Likes, GrewTame };
Petted strokeAnimal(const AnimalsDef& def, AnimalBond& b, float now);
bool takesHay(const AnimalsDef& def, const AnimalBond& b, float now);
// It eats a handful. True when that made it tame.
bool feedAnimal(const AnimalsDef& def, AnimalBond& b, float now);
// Sophia is at it for `dt` seconds. True when it trusts her from now on.
bool wooAnimal(const AnimalsDef& def, AnimalBond& b, float dt);
bool givesMilk(const AnimalsDef& def, const AnimalDef& a, const AnimalBond& b, float now);
bool milkThere(const AnimalsDef& def, const std::map<std::string, AnimalBond>& known, float now); // any of them does

// Where they are in it.
struct MilkLesson {
    enum class Is { Waits, Shows, His, Ends, Left } is = Is::Waits; // Left: he walked off
    int step = 0;
    float t = 0.f;     // s in this part of it
    float quiet = 0.f; // s since she said anything
    const AnimalsDef::Lesson::Step* now(const AnimalsDef::Lesson& def) const;
    bool over(const AnimalsDef::Lesson& def) const; // she gets up
};
// `away`: m between them; `speaks`: she is saying something; `tries`: his hands are at it. Returns the line she says now.
std::string lessonAdvance(MilkLesson& l, const AnimalsDef::Lesson& def, float away, bool speaks, bool tries, float dt);

// A young one keeps near its mother and comes to her for milk now and then.
struct Young {
    enum class Is { Roams, Comes, Drinks } is = Is::Roams;
    float left = 20.f; // s, until the next of them
    float side = 1.f;  // of its mother, 1 or -1: kept for as long as it is with her
};
// `off`: m from its place at her flank; `free`: she stands for it now; `rnd`: 0..1.
void youngAdvance(Young& y, const AnimalsDef& def, float off, bool free, float dt, float rnd);
// Where it walks next to get from `is` to `goal`, both seen from the udder (x to her side, y to her head):
// out to the side, along her, and in to her flank.
glm::vec2 youngWay(glm::vec2 is, glm::vec2 goal, float side);

// The stray comes along: a tame one with him, any for the hay in his bag.
bool strayFollows(const AnimalBond& b, int hay);

std::string aboutAnimal(const std::string& words, const AnimalDef& a); // its name in place of "{}"

} // namespace vf::game
