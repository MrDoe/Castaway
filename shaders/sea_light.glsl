// How much daylight is under water, and the colour of the open water there: one place for
// all the passes that draw it (common_base.glsl, post.comp, micro_shade.glsl, sea.frag).
//
// It goes with the sky's light, not with the sun alone: as the sun sets the sea is still lit
// from above, it dims through dusk, and by night the moon leaves a dark blue in which near
// things can be made out. (It used to be black from sunset on, as if the sea were gone.)
#ifndef VF_SEA_LIGHT_GLSL
#define VF_SEA_LIGHT_GLSL
const vec3 kSeaOpen = vec3(0.016, 0.142, 0.244); // far away in the water, by day
float seaDay(float sunY) { return mix(0.16, 1.0, smoothstep(-0.30, 0.40, sunY)); }
vec3 seaWater(float sunY) { return kSeaOpen * seaDay(sunY); }
#endif
