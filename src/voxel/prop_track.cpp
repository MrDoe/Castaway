#include "voxel/prop_track.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace vf {
namespace voxel {

bool readPropTrack(const std::string& path, PropTrack& out, std::string& err)
{
    out = PropTrack {};
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        err = "cannot open '" + path + "'";
        return false;
    }
    char magic[8] = {};
    uint32_t head[4] = {};
    in.read(magic, sizeof(magic));
    in.read(reinterpret_cast<char*>(head), sizeof(head));
    if (!in || std::memcmp(magic, "VFTRACK1", 8) != 0) {
        err = "'" + path + "' is not a prop track";
        return false;
    }
    const uint32_t bones = head[0], fps = head[1], frames = head[2];
    if (bones < 1 || bones > 256 || fps < 1 || fps > 240 || frames < 1 || frames > 100000) {
        err = "'" + path + "': bad size";
        return false;
    }
    PropTrack t;
    t.joint = head[3];
    in.read(reinterpret_cast<char*>(&t.jointAt), 12);
    in.read(reinterpret_cast<char*>(&t.lying), 12);
    t.held.resize(bones);
    for (PropTrack::Held& h : t.held) {
        float p[7] = {};
        in.read(reinterpret_cast<char*>(p), sizeof(p));
        in.read(reinterpret_cast<char*>(h.bone), sizeof(h.bone));
        in.read(reinterpret_cast<char*>(h.weight), sizeof(h.weight));
        h.rest.pos = { p[0], p[1], p[2] };
        h.rest.turn = glm::normalize(glm::quat(p[6], p[3], p[4], p[5]));
    }
    t.data.resize(size_t(bones) * frames * 7);
    in.read(reinterpret_cast<char*>(t.data.data()), std::streamsize(t.data.size() * sizeof(int16_t)));
    if (!in) {
        err = "'" + path + "' ends too early";
        return false;
    }
    t.bones = int(bones);
    t.frames = int(frames);
    t.fps = float(fps);
    out = std::move(t);
    return true;
}

void PropTrack::resize(float k)
{
    size *= k;
    jointAt *= k;
    lying *= k;
    for (Held& h : held)
        h.rest.pos *= k;
}

void PropTrack::sample(float t, std::vector<PropPose>& out) const
{
    out.resize(size_t(bones));
    if (!valid())
        return;
    const float at = std::clamp(t * fps, 0.f, float(frames - 1));
    const int f = std::min(int(at), frames - 1), g = std::min(f + 1, frames - 1);
    const float w = at - float(f);
    const auto read = [&](int frame, int bone) {
        const int16_t* v = &data[(size_t(frame) * size_t(bones) + size_t(bone)) * 7];
        PropPose p;
        p.pos = glm::vec3(v[0], v[1], v[2]) * (1e-4f * size);
        p.turn = glm::normalize(glm::quat(float(v[6]), float(v[3]), float(v[4]), float(v[5])));
        return p;
    };
    for (int k = 0; k < bones; ++k) {
        const PropPose a = read(f, k), b = read(g, k);
        out[size_t(k)].pos = glm::mix(a.pos, b.pos, w);
        out[size_t(k)].turn = glm::slerp(a.turn, b.turn, w);
    }
}

} // namespace voxel
} // namespace vf
