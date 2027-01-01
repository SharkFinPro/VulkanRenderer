// The body of Grid.frag and GridFogged.frag
#include "common/SceneColor.glsl"
#ifdef VKE_FOGGED
#include "post/FogSample.glsl"
#endif

// Blending in linear light shows more of a bright line over a dark surface, and more of a bright sky through an axis:
// other coverages keep the grid about as faint, and its axes as strong, as in the display space
const float MINOR_ALPHA = lightsInLinearSpace ? 0.04 : 0.1;
const float MAJOR_ALPHA = lightsInLinearSpace ? 0.14 : 0.3;
const float AXIS_ALPHA = lightsInLinearSpace ? 0.99 : 0.9;

layout(push_constant) uniform GridPC {
  mat4 viewProj;
  vec3 viewPosition;
} pc;

layout(location = 0) in vec3 nearPoint;
layout(location = 1) in vec3 farPoint;

layout(location = 0) out vec4 outColor;

vec4 gridColor(vec3 position, int minor, int major)
{
  float lineWidth = 1.0;
  float axisWidth = 2.0;

  // Axis Highlights
  vec2 axisDistance = abs(position.xz) / fwidth(position.xz);

  float axisAlphaX = 1.0 - smoothstep(0.0, axisWidth, axisDistance.y);
  if (axisAlphaX > 0.0)
  {
    return vec4(1, 0, 0, AXIS_ALPHA * axisAlphaX);
  }

  float axisAlphaZ = 1.0 - smoothstep(0.0, axisWidth, axisDistance.x);
  if (axisAlphaZ > 0.0)
  {
    return vec4(0, 0, 1, AXIS_ALPHA * axisAlphaZ);
  }

  // Major Grid
  vec2 majorPos = position.xz / (minor * major);
  vec2 majorGrid = abs(fract(majorPos - 0.5) - 0.5) / fwidth(majorPos);
  float majorLine = min(majorGrid.x, majorGrid.y);
  float majorAlpha = 1.0 - smoothstep(0.0, lineWidth, majorLine);

  if (majorAlpha > 0.0)
  {
    return vec4(1, 1, 1, MAJOR_ALPHA * majorAlpha);
  }

  // Minor Grid
  vec2 minorPos = position.xz / minor;
  vec2 minorGrid = abs(fract(minorPos - 0.5) - 0.5) / fwidth(minorPos);
  float minorLine = min(minorGrid.x, minorGrid.y);
  float minorAlpha = 1.0 - smoothstep(0.0, lineWidth, minorLine);

  if (minorAlpha > 0.0)
  {
    return vec4(1, 1, 1, MINOR_ALPHA * minorAlpha);
  }

  return vec4(0, 0, 0, 0);
}

void main() {
  float t = -nearPoint.y / (farPoint.y - nearPoint.y);

  if (t <= 0)
  {
    discard;
  }

  vec3 fragPosition = nearPoint + t * (farPoint - nearPoint);

  vec4 clipSpacePosition = pc.viewProj * vec4(fragPosition.xyz, 1.0);
  float depth = clipSpacePosition.z / clipSpacePosition.w;

  // Pulled forward so the grid wins against a surface lying on its plane: by half a pixel of the plane's slope, which
  // covers every sample's depth, and a few float steps for rounding where the plane faces the camera
  gl_FragDepth = depth - (0.5 * fwidth(depth) + 1e-6);

  float dist = distance(fragPosition, pc.viewPosition);
  float fadeout = exp(-dist * 0.0025);

  outColor = gridColor(fragPosition, 1, 10) * fadeout;

#ifdef VKE_FOGGED
  outColor.rgb = fogBlendedColor(outColor.rgb, fogToFragment(depth));
#endif
}
