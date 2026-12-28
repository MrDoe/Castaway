// How much daylight is under water, and the colour of the open water there: one place for
// all the passes that draw it (common_base.glsl, post.comp, micro_shade.glsl, sea.frag).
//
// It goes with the sky's light, not with the sun alone: as the sun sets the sea is still lit
// from above, it dims through dusk, and by night the moon leaves a dark blue in which near
// things can be made out. (It used to be black from sunset on, as if the sea were gone.)
#ifndef VF_SEA_LIGHT_GLSL
#define VF_SEA_LIGHT_GLSL
const vec3 kSeaOpen = vec3(0.004, 0.044, 0.066);  // far away in the water, by day: the film's deep blue
const vec3 kSeaDusk = vec3(0.0026, 0.0227, 0.0390); // and at night
const float kSeaMurk = 0.105; // how much of the sight a metre takes: some ten metres to see well, as in the film
float seaDay(float sunY) { return mix(0.16, 1.0, smoothstep(-0.30, 0.40, sunY)); }
vec3 seaWater(float sunY) { return mix(kSeaDusk, kSeaOpen, smoothstep(-0.30, 0.40, sunY)); }
// the open water is lighter and greener towards the surface, darker below: `up` = the ray's y
vec3 seaTowards(float up) { return mix(vec3(0.70, 0.72, 0.78), vec3(3.0, 2.7, 2.1), smoothstep(-0.25, 0.45, up)); }
#endif
