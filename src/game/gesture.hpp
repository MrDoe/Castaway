#pragma once
// Her body in a talk: where her eyes and head go while she listens, thinks and
// speaks. The shares and seconds are game.json's sophia.gaze.
#include "game/game_data.hpp"
#include "game/game_state.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace vf::game {

// How she looks at him now: the last entry whose flag he has, the first one while
// she is cool towards him; without data the plain one.
const SophGazeDef& sophiaGazeNow(const GameData& data, const GameState& state);

enum class Attention { None, Listening, Thinking, Speaking };

struct BodyTalk {
    glm::vec2 eyes { 0.f };          // rad off him: yaw, pitch (up)
    glm::vec3 head { 0.f };          // degrees: down, aside, tilt
    float smile = 0.f, lids = 1.f;   // of a flirt, on top of what she feels
};

class BodyLanguage {
public:
    explicit BodyLanguage(uint32_t seed = 1);
    void nod();
    void shake();
    // `loudness` 0..1 of her voice; `strength` 0..1 of her feeling.
    BodyTalk step(Attention now, const SophGazeDef& gaze, const SophFeelDef& feel, float strength, float loudness,
                  float dt);
    bool flirting() const { return m_flirt >= 0.f; }

private:
    float roll(float lo, float hi);

    uint32_t m_seed;
    Attention m_was = Attention::None;
    BodyTalk m_now;
    float m_live = 0.f;                    // 0..1: in a talk at all
    bool m_off = false, m_turned = false;  // her eyes are off him; ... because of what she feels
    float m_eyesFor = 0.f;                 // s until that changes
    glm::vec2 m_offTo { 0.f }, m_eyes { 0.f };
    glm::vec3 m_pose { 0.f };              // of her head, without nods
    float m_nodAt = -1.f, m_smallNod = -1.f, m_shakeAt = -1.f; // s into it, < 0 none
    float m_nodIn = 8.f, m_nodDepth = 5.f;
    float m_mean = 0.f, m_stress = 0.f, m_sway = 0.f;
    float m_flirt = -1.f, m_flirtLasts = 3.f, m_flirtIn = -1.f, m_flirtKeeps = 1.f, m_side = 1.f;
    SophGazeDef m_flirts;                  // the one under way
};

// How far her head goes round and up to him (rad: aside, up), his face being `off`
// her own line of sight; `aside`: what her neck has left to that side. The last
// of the way is for her eyes.
glm::vec2 faceHim(glm::vec2 off, float aside);

// ---- her hands: seldom, never two at once, each fitting the moment

struct HandScene {
    Attention attention = Attention::None;
    std::string feel = "calm";
    float apart = 2.f, loudness = 0.f, rhythm = 1.f;
    bool cool = false, seated = false;
    bool full = false;      // she carries something
    bool asked = false;     // her last sentence was a question
    bool aboutHim = false;  // this one is about him ("you")
    bool back = false;      // he was away for long
    bool flirting = false;
    std::string pose;       // the clip she is in, "" = none
};

struct HandNow {
    std::string id;         // "" = her hands are at rest
    float t = 0.f;          // s into it, in the time of its clip
    float size = 1.f, speed = 1.f;
};

class Hands {
public:
    explicit Hands(uint32_t seed = 1);
    void sentence();        // she begins one
    void drewBack();        // he did, when she touched him: not again in this talk
    void talkOver();
    HandNow step(const std::vector<SophGestureDef>& all, const GameState& state, const SophGazeDef& gaze,
                 const HandScene& scene, float dt);

private:
    float roll(float lo, float hi);

    uint32_t m_seed;
    HandNow m_now;
    std::string m_last;
    float m_lasts = 0.f;
    bool m_loops = false;
    int m_sentences = 0, m_lastIn = -9;
    float m_selfIn = 0.f, m_himIn = 0.f;    // s until she may again
    float m_openFor = 0.f;                  // s since there was a reason for closed arms
    float m_since = 0.f;                    // s in this attention
    float m_wait = 0.f;
    bool m_may = true, m_away = false, m_flirted = false;
    int m_flirts = 0;
    Attention m_was = Attention::None;
};

// How quickly she takes it up, from the seconds he let pass before his last answers.
float talkRhythm(const std::vector<float>& hisPauses, bool fond);
// Does she come nearer as a talk begins?
bool stepsNearer(float apart, const SophGazeDef& gaze, bool cool, bool seated);
// He walks on as they talk: does she walk, too? She lets him get a little way
// ahead first, and then comes up beside him.
bool comesAlong(float apart, bool walking);

} // namespace vf::game
