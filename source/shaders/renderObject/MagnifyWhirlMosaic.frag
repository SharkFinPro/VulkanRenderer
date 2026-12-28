#version 450
#extension GL_GOOGLE_include_directive : require
#include "../common/SceneData.glsl"

layout(set = 1, binding = 0) uniform sampler2D texSampler;
layout(set = 1, binding = 1) uniform sampler2D specSampler;

layout(push_constant) uniform MagnifyWhirlMosaicPC {
  float lensS;
  float lensT;
  float lensRadius;
  float magnification;
  float whirl;
  float mosaic;
} pc;

layout(location = 0) in vec3 fragPos;
layout(location = 1) in vec2 fragTexCoord;
layout(location = 2) in vec3 fragNormal;
// Written by the shared vertex shader; only some fragment shaders need the object
layout(location = 3) flat in uint fragObject;

layout(location = 0) out vec4 outColor;

// The lens and the mosaic stay where they are on the model while the texture moves under them
vec3 sampleTexture(vec2 uv)
{
  return texture(texSampler, transformTextureCoord(uv, objects[fragObject].textureTransform)).rgb;
}

void main()
{
  vec2 lensST = vec2(pc.lensS, pc.lensT);

  vec2 st = fragTexCoord - lensST;
  float r = length(st);

  if (r > pc.lensRadius)
  {
    vec3 texColor = sampleTexture(fragTexCoord);

    outColor = vec4(texColor, 1.0);
    return;
  }

  // Magnify
  float rp = r / pc.magnification;

  // Whirl
  float theta = atan(st.t, st.s);
  float thetap = theta - pc.whirl * rp;

  // Magnify + Whirl
  st = rp * vec2(cos(thetap), sin(thetap));

  // Restore Coordinates
  st += lensST;

  // Mosaic
  int numins = int(st.s / pc.mosaic);
  int numint = int(st.t / pc.mosaic);

  float m = pc.mosaic;
  float sc = numins * m;
  float tc = numint * m;

  st.s = sc;
  st.t = tc;

  // Sample final texture
  vec3 texColor = sampleTexture(st);
  outColor = vec4(texColor, 1.0);
}