// The G-buffer's normal encoding: a unit vector as the two components of an octahedron unfolded onto [-1, 1]^2, the
// lower hemisphere folded over the corners. Written in the subset GLSL and GLM share (no swizzles, inout, layout or
// resources), so the gbuffer check compiles this file as C++.
#ifndef VKE_GBUFFER_NORMAL_GLSL
#define VKE_GBUFFER_NORMAL_GLSL

// 1 or -1, and 1 for 0, so a normal on a fold keeps a side
float octahedronSign(float value)
{
  return value >= 0.0f ? 1.0f : -1.0f;
}

// normal need not be of unit length. A zero vector, which has no direction, gives (0, 0), the code of +Z.
vec2 encodeNormal(vec3 normal)
{
  float sum = abs(normal.x) + abs(normal.y) + abs(normal.z);
  if (!(sum > 0.0f))
  {
    return vec2(0.0f, 0.0f);
  }

  float x = normal.x / sum;
  float y = normal.y / sum;

  if (normal.z < 0.0f)
  {
    return vec2((1.0f - abs(y)) * octahedronSign(x), (1.0f - abs(x)) * octahedronSign(y));
  }

  return vec2(x, y);
}

// The unit vector a code stands for
vec3 decodeNormal(vec2 code)
{
  float z = 1.0f - abs(code.x) - abs(code.y);
  float fold = max(-z, 0.0f);

  return normalize(vec3(code.x - fold * octahedronSign(code.x), code.y - fold * octahedronSign(code.y), z));
}

#endif
