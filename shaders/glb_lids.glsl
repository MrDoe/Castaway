#ifndef GLB_LIDS_GLSL
#define GLB_LIDS_GLSL
// Her eyelids (glb_mesh.vert moves them, glb_mesh.frag paints them). All lengths are in mm
// of a head whose eyes are 67 mm apart, seen from the front: y up from the eye's middle,
// i sideways from it towards the nose. Measured in the figure, mean of both eyes.

// The edges of the lids, as the eye opening is cut: x = upper, y = lower.
vec2 lidEdges(float i)
{
    const float c = i - 0.7;
    return vec2(2.4 - (c < 0.0 ? 0.0301 * c * c : 0.0127 * pow(max(c, 1e-4), 2.5)),
                -5.8 + (i < 0.0 ? 0.00757 * pow(max(-i, 1e-4), 2.4)
                                : 0.0518 * pow(max(i, 1e-4), 1.4)));
}

// The fold above the upper lid. It stays where it is: the lid slides out from under it.
float lidFold(float i)
{
    const float c = i - 2.5;
    return 8.2 - (c < 0.0 ? 0.0143 * c * c : 0.0107 * pow(max(c, 1e-4), 2.6));
}

// How far the upper lid is down, 0 .. 1.06 (a blink goes down to lid 0.15).
float lidShut(float lid) { return min(1.25 * (1.0 - lid), 1.06); }

// How far the upper lid's edge has come down at i (h = the opening's height there).
float lidDrop(float h, float shut)
{
    return shut * (0.97 * h + 0.5 * smoothstep(0.0, 2.0, h));
}

// The closed lid's edge in the picture of the closed eyes (tools/sophia_face/ingame/lids.py).
float lidLashLine(float i)
{
    const float o = max(-9.0 - i, 0.0);
    return -4.0 + 2.6 * smoothstep(-7.0, 13.0, i) + 0.022 * o * o;
}

// The upper lid's edge now, led on beyond both corners as in that picture.
float lidLine(float i, float shut)
{
    const float in_ = clamp(i, -12.4, 12.6); // the corners of the opening
    const vec2 e = lidEdges(in_);
    return e.x - lidDrop(max(e.x - e.y, 0.0), shut) + lidLashLine(i) - lidLashLine(in_);
}
#endif
