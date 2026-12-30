#pragma once
// The hand signs of two who dive: she asks him whether all is well, he answers
// (`E`), she shows that her air is low. Plain rules, without the game.
#include <glm/glm.hpp>

namespace vf::game {

enum class DiveSign { None, Ok, Up, Look };

struct SignTalk {
    DiveSign shows = DiveSign::None;
    float t = 0.f;       // s she has shown it
    int asked = 0;       // times she has asked and had no answer
    bool nearer = false; // she comes to 1.0 m of him
    bool goesUp = false, worried = false;
    float waits = 0.f;   // s since she asked, as far as he saw it
    bool open() const { return asked > 0 && !goesUp; } // she has asked and waits
};

struct SignScene {
    bool heAnswers = false, heSees = false, wantsToAsk = false, hersIsLow = false;
};

inline constexpr float kSignShown = 2.4f;  // s she holds a question up,
inline constexpr float kSignAnswer = 1.2f; // and her answer to his
inline constexpr float kSignWaits = 6.f;   // s until she asks again, and until she goes up

void signStep(SignTalk& talk, const SignScene& s, float dt);
// Is `E` his "All right"?
bool signTakesUse(const SignTalk& talk, bool somethingAimedAt);
// Is she where he sees her sign: near, and not far from the middle of his view?
bool seesSign(glm::vec3 eye, glm::vec3 looks, glm::vec3 her);

} // namespace vf::game
