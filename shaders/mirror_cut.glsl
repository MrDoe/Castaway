// The view a mirror shows (src/app/frame/record_mirror.cpp) is drawn from the
// eye's image behind the glass: everything between that image and the glass has
// to be left out. The glass's plane comes in the w of the four camera vectors
// (RaymarchPush, cutPlane): n.xyz and d, a point is kept where the result is
// above 0. All zero in every ordinary view: nothing is cut.
//
// Include after the push constant block `pc`.
#ifndef VF_MIRROR_CUT_GLSL
#define VF_MIRROR_CUT_GLSL

vec4 mirrorPlane() { return vec4(pc.camPos.w, pc.camRight.w, pc.camUp.w, pc.camFwd.w); }
bool mirrorView() { return any(notEqual(mirrorPlane().xyz, vec3(0.0))); }
// metres in front of the glass; positive in an ordinary view
float beforeMirror(vec3 p) { return mirrorView() ? dot(mirrorPlane().xyz, p) + mirrorPlane().w : 1.0; }

#endif
