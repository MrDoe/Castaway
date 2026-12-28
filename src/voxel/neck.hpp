#pragma once
// How a person's neck turns with the head. Exported skeletons put the two joints
// where their bones end (the head's in the middle of the skull) and let the skin
// change from one bone to the next within two centimetres: turned aside, the head
// slid off the neck, and the neck took the shoulders' skin along.
#include "voxel/glb_mesh.hpp"
#include "voxel/micro_rig.hpp"

namespace vf::voxel {

// The skin of the neck, held anew by chest, neck and head: the turn goes evenly up
// the neck, the shoulders stay with the chest. The model stands upright, facing +Z.
// Gives the true joints of neck and head; not `ok` for a model without the three.
NeckPivots evenNeck(GlbModel& model);

} // namespace vf::voxel
