#include "game/dive_signs.hpp"

namespace vf::game {

void signStep(SignTalk& talk, const SignScene& s, float dt)
{
    if (s.hersIsLow && !talk.worried) {
        if (talk.shows != DiveSign::Up)
            talk = { .shows = DiveSign::Up };
        talk.t += dt;
        return;
    }
    talk.t += talk.shows == DiveSign::None ? 0.f : dt;
    if (talk.goesUp) // (until they are up: the game begins it anew there)
        return;
    if (talk.shows == DiveSign::Up)
        talk = {};
    if (!talk.open()) {
        if (talk.shows == DiveSign::Ok && talk.t >= kSignAnswer)
            talk = {};
        if (s.wantsToAsk && s.heSees && talk.shows == DiveSign::None)
            talk = { .shows = DiveSign::Ok, .asked = 1 };
        return;
    }
    if (s.heAnswers) {
        talk = { .shows = DiveSign::Ok };
        return;
    }
    if (talk.shows == DiveSign::Ok && talk.t >= kSignShown)
        talk.shows = DiveSign::None, talk.t = 0.f;
    if (!s.heSees)
        return;
    talk.waits += dt;
    if (talk.waits < kSignWaits)
        return;
    talk.waits = talk.t = 0.f;
    if (talk.asked == 1) {
        talk.asked = 2;
        talk.nearer = true;
        talk.shows = DiveSign::Ok;
    } else {
        talk.goesUp = talk.worried = true;
        talk.shows = DiveSign::Up;
    }
}

bool signTakesUse(const SignTalk& talk, bool somethingAimedAt) { return talk.open() && !somethingAimedAt; }

bool seesSign(glm::vec3 eye, glm::vec3 looks, glm::vec3 her)
{
    const glm::vec3 to = her - eye;
    const float far = glm::length(to);
    return far > 1e-3f && far <= 6.f && glm::dot(to / far, glm::normalize(looks)) >= 0.766f; // 40 degrees
}

} // namespace vf::game
