#pragma once
#include <glm/glm.hpp>

// Two who are fond of each other go somewhere together: does she take his hand,
// and when does she let go of it again?

namespace vf::game {

// The two as they are on foot just now.
struct HandWay {
    bool fond = false;     // she is in love with him, and no quarrel
    bool together = false; // they are going somewhere together
    bool his = false;      // a hand of his is free, and one of hers
    bool hers = false;
    bool room = false;     // for two side by side
    bool talk = false;     // a talk is open
    bool there = true;     // she is on the side of him where the free hand is
    float apart = 0.f;     // m between the two
    float step = 0.f;      // m between the floors they stand on
    float pace = 0.f;      // m/s he walks
};

// Where she goes to walk at his side: `beside` m off on the side `out` points to, he
// going along `way`. From his other side round behind him, never through him.
glm::vec2 toHisSide(const glm::vec2& here, const glm::vec2& him, const glm::vec2& way, const glm::vec2& out, float beside);

// Which way his body faces, his hand in hers (`up` 0..1, how far): along the way they go.
// His look alone goes round, or his arm would be turned away from her. Headings in radians.
float bodyInHand(float look, float way, float up);

constexpr float kHandPace = 0.8f; // of his walk, with her hand in his

class HandInHand {
public:
    bool step(const HandWay& w, float dt); // true while they hold hands
    // Would she take his hand now if she were at his side? (then she goes there)
    bool wants(const HandWay& w) const;
    bool held() const { return m_held; }
    float up() const { return m_up; } // 0..1, how far the two hands have come together

private:
    bool m_held = false;
    float m_up = 0.f;
    float m_still = 0.f; // s he has stood
    float m_far = 0.f;   // s she has been too far off for it
    float m_wait = 0.f;  // s until she takes it again
};

} // namespace vf::game
