// One Instance2D (components/pipelines/implementations/vertexInputs/Instance2D.h)
#include "../common/SceneColor.glsl"

layout(location = 0) in vec4 inAxes;
layout(location = 1) in vec2 inTranslation;
layout(location = 2) in vec4 inBounds;
layout(location = 3) in vec4 inUV;
layout(location = 4) in vec4 inColor;

// In the units of the 2D coordinate space
layout(push_constant) uniform Screen {
  vec2 size;
} screen;

vec4 toClip(vec2 pos)
{
  vec2 transformed = mat2(inAxes.xy, inAxes.zw) * pos + inTranslation;

  return vec4(2.0 * transformed / screen.size - 1.0, 0.0, 1.0);
}

// The fill as the scene holds it
vec4 instanceColor()
{
  return vec4(sceneColor(inColor.rgb), inColor.a);
}

// A corner of the unit square for a four vertex triangle strip
vec2 stripCorner()
{
  return vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1);
}
