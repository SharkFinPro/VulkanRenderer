// The body of Line.frag and LineFogged.frag
#ifdef VKE_FOGGED
#include "post/FogSample.glsl"
#endif

layout(location = 0) in vec4 inColor;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = inColor;

#ifdef VKE_FOGGED
    outColor.rgb = fogBlendedColor(outColor.rgb, fogToFragment(gl_FragCoord.z));
#endif
}
