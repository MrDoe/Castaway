#ifndef GLB_EYE_GLSL
#define GLB_EYE_GLSL
// Her eyeballs (glb_mesh.frag). The file gives a round ball; what makes an eye of it is drawn
// here: the iris lies behind a clear, more strongly curved cornea, so it has depth and moves
// against its rim, lids and lashes shade the white, and the wet front mirrors sky and sun.
// Lengths in mm of a head whose eyes are 67 mm apart, as in glb_lids.glsl.

const float kIrisHalf = 0.512; // sine of the angle the iris takes up on the ball, from its middle

struct EyeSpot
{
    vec3 q;       // where on the ball, seen from its middle; the pupil lies along +z
    vec3 rd;      // the line of sight, in the same frame
    mat3 toWorld; // from that frame to the world
    mat3 head;    // from her rest pose to the world
    float i, y;   // on her face: towards the nose, up from the eye's middle
    float before; // the upper lid's edge above it, as it stands before it in this view
    float under;  // the same, straight ahead
    float above;  // how far above the lower lid's edge
    float shut;
};

mat3 eyeAxis(vec3 u, float a)
{
    const float s = sin(a), c = cos(a), k = 1.0 - c;
    return mat3(c + u.x * u.x * k, u.y * u.x * k + u.z * s, u.z * u.x * k - u.y * s,
                u.x * u.y * k - u.z * s, c + u.y * u.y * k, u.z * u.y * k + u.x * s,
                u.x * u.z * k + u.y * s, u.y * u.z * k - u.x * s, c + u.z * u.z * k);
}

// `rest`: the point in her rest pose (the ball turned already), `p`: in the world. `anim`: row 0
// of her face table (jaw, yaw, pitch, lid).
EyeSpot eyeSpot(vec3 rest, vec3 p, vec3 rd, vec3 eyeL, vec3 eyeR, vec4 anim)
{
    EyeSpot e;
    const bool left = distance(rest, eyeL) < distance(rest, eyeR);
    const vec3 lat = normalize(eyeR - eyeL);
    const vec3 d = (rest - (left ? eyeL : eyeR)) / (distance(eyeL, eyeR) / 67.0);
    // how her head stands in the world, from the same triangle in both
    const vec3 a = dFdx(rest), A = dFdx(p);
    const vec3 r1 = normalize(a), r3 = normalize(cross(a, dFdy(rest))), w1 = normalize(A), w3 = normalize(cross(A, dFdy(p)));
    e.head = mat3(w1, cross(w3, w1), w3) * transpose(mat3(r1, cross(r3, r1), r3));
    const mat3 turn = eyeAxis(vec3(0.0, 1.0, 0.0), anim.y) * eyeAxis(lat, -anim.z);
    e.toWorld = e.head * turn;
    e.q = normalize(transpose(turn) * d);
    e.rd = normalize(transpose(e.toWorld) * rd);
    e.i = dot(d, left ? lat : -lat);
    e.y = d.y;
    e.shut = lidShut(anim.w);
    const float line = lidLine(e.i, e.shut);
    const vec3 sight = transpose(e.head) * rd;
    e.before = line - (d.y - sight.y * 3.0 / max(-sight.z, 0.3));
    e.under = line - d.y;
    e.above = d.y - lidEdges(clamp(e.i, -12.4, 12.6)).y;
    return e;
}

float eyeHash(float k) { return fract(sin(k * 12.9898) * 43758.5453); }

// Threads of the iris: noise round the circle, `n` of them.
float eyeThreads(float angle, float n, float seed)
{
    const float x = (angle / 6.2831853 + 0.5) * n, k = floor(x), f = x - k;
    return mix(eyeHash(mod(k, n) + seed), eyeHash(mod(k + 1.0, n) + seed), f * f * (3.0 - 2.0 * f));
}

// The cornea's normal there, in the ball's frame.
vec3 corneaNormal(EyeSpot e)
{
    const float out_ = length(e.q.xy) / kIrisHalf;
    return normalize(e.q + vec3(e.q.xy, 0.0) * 0.75 * smoothstep(1.12, 0.80, out_));
}

// The white, `i` towards the nose: redder in the corners.
vec3 eyeWhite(float i)
{
    const float corner = max(smoothstep(6.5, 12.0, i), 0.7 * smoothstep(8.0, 13.0, -i));
    return mix(vec3(0.42, 0.365, 0.335), vec3(0.30, 0.175, 0.150), corner);
}

// How much light lids and lashes leave there.
float eyeShade(EyeSpot e)
{
    const float lid = 1.0 - mix(0.66, 0.85, clamp(e.shut, 0.0, 1.0)) * exp(-max(e.under, 0.0) / 3.0);
    const float lash = 1.0 - 0.88 * smoothstep(2.0, 0.3, e.before);
    const float low = 1.0 - 0.30 * exp(-max(e.above, 0.0) / 0.9);
    const float corner = 1.0 - 0.45 * max(smoothstep(7.0, 12.5, e.i), smoothstep(8.0, 12.5, -e.i));
    return lid * lash * low * corner;
}

// `fine`: mm of the ball per pixel; `day`: 1 in full light, when the pupil is small.
vec3 eyePaint(EyeSpot e, float fine, float day)
{
    const float out_ = length(e.q.xy) / kIrisHalf; // 1: where the white begins
    vec3 paint = eyeWhite(e.i);
    if (out_ < 1.25 && e.q.z > 0.0) {
        // through the cornea to the iris behind it
        const vec3 in_ = refract(e.rd, corneaNormal(e), 1.0 / 1.336);
        const vec3 at = e.q + in_ * max(e.q.z - 0.80, 0.0) / max(-in_.z, 0.35);
        const float r = length(at.xy) / kIrisHalf, angle = atan(at.y, at.x);
        const float seen = smoothstep(0.50, 0.12, fine); // threads finer than a pixel: their mean
        const float wavy = angle + 0.05 * sin(9.0 * r + 3.0 * angle);
        const float threads = mix(0.5, 0.55 * eyeThreads(wavy, 74.0, 3.0) + 0.45 * eyeThreads(wavy, 31.0, 17.0), seen);
        const float pupil = mix(0.52, 0.36, day), soft = max(0.05, 0.16 * fine);
        const float off = (r - pupil - 0.16) / 0.13;
        const float ring = exp(-off * off); // the lighter frill round the pupil
        vec3 iris = mix(vec3(0.0075, 0.0052, 0.0040), vec3(0.058, 0.034, 0.0200), clamp(2.3 * (threads - 0.5) + 0.36 + 0.40 * ring, 0.0, 1.0));
        iris *= mix(1.0, 0.22, smoothstep(0.66, 0.98, r)); // its dark rim
        iris = mix(vec3(0.0025), iris, smoothstep(pupil - soft, pupil + soft, r));
        const float edge = max(0.055, 0.16 * fine);
        paint = mix(iris, paint, smoothstep(1.0 - edge, 1.0 + edge, out_));
    }
    return paint;
}
#endif
