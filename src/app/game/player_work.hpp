#pragma once
// What the player's work with a tool shares between game_mode and player_work.
namespace vf::app {

// The bodies' measures in the code (m), Sophia's clips and the track of her bag were
// made for a Sophia of this scale and a player with his eyes at this height: how big
// they are now, against that.
inline constexpr float kSophiaMadeAt = 1.15f, kPlayerMadeAt = 1.6f;
inline float sophiaSize(float scale) { return scale / kSophiaMadeAt; }
inline float playerSize(float eye) { return eye / kPlayerMadeAt; }
// His eyes over his seat, as a share of their height as he stands: on the log, on the ground.
inline float seatedEye(bool log) { return log ? 0.62f : 0.50f; }

inline constexpr float kWorkStroke = 0.62f; // one blow that can be watched (s)
inline constexpr float kWorkImpact = 0.55f * kWorkStroke; // from the swing's start to the hit
// height at which the game parks its spare models (game_mode.cpp kHeldParking)
inline constexpr float kParkingY = 38.f;
// where the models of chopped things wait, along z from the held tools
// s after her hand has gone out for the cob he gives her: it is hers
constexpr float kCobTaken = 0.95f;

inline float chopSlotZ(int slot) { return 40.f + 3.f * float(slot); }

} // namespace vf::app
