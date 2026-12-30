// How the body of a sea animal moves as it swims. Its model's joints say by their names what they
// do (tools/isle_sea_animals.py): "swim" the root, "back.N" a link of a spine that beats from side
// to side, "wing.L.N" of a wing that a wave runs through, "flip.L.N" of a flipper that rows up and
// down, "hind.L" one that steers, "tail.N" one that trails, "head" what holds its course.
#pragma once

#include "voxel/micro_rig.hpp"

#include <string>
#include <vector>

namespace vf::voxel {

bool swimJoint(const std::string& name); // the root of such a model
// The local rotation of each bone at time `t` (s). `up` is +y, it swims to +z.
void swimPose(const MicroRig& rig, float t, std::vector<glm::mat3>& local);

// How far (m) a swimmer goes above its own depth `y`, `half` its half height, where the ground
// under and before it reaches up to `top`: over it in time, never out of the sea, and down again.
float swimLift(float lift, float y, float half, float top, float dt);

} // namespace vf::voxel
