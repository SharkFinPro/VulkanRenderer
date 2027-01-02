#ifndef VKE_SMOOTHINGMATH_GLSL
#define VKE_SMOOTHINGMATH_GLSL

// A vertex of a smoothed skin in a pose (RigSmoothing.h). In the subset GLSL and GLM share: the riggedModelImport check
// compiles it as C++. Include Skinning.glsl first, and define SmoothedPart smoothedPart(uint index).

// Mirrors SmoothedPart in RigSmoothing.h: 16 bytes
struct SmoothedPart {
  vec3 position;
  uint jointAndWeight;
};

SmoothedPart smoothedPart(uint index);

struct SmoothedPose {
  // Where the joints have the smoothed point
  vec3 position;
  // How they turn and scale what the passes took from it
  mat3 turn;
  float scale;
};

mat3 smoothingCofactors(mat3 m)
{
  return mat3(cross(m[1], m[2]), cross(m[2], m[0]), cross(m[0], m[1]));
}

// The turn in a blended matrix, and the mirroring, without what blending shrank: its polar decomposition by Newton's
// method, scaled so that it also gets there from a nearly flat one. Where the joints cancel each other out there is no
// turn to find, and it stays shrunk.
mat3 smoothingTurn(mat3 blended, float scale)
{
  if (scale <= 0.0)
  {
    return mat3(0.0);
  }

  const float oneHalf = 0.5;
  mat3 turn = blended / scale;

  for (int i = 0; i < 6; ++i)
  {
    const mat3 cofactors = smoothingCofactors(turn);
    const float determinant = dot(turn[0], cofactors[0]);

    if (abs(determinant) < 1e-3)
    {
      return turn;
    }

    const float larger = pow(abs(determinant), -1.0 / 3.0);
    turn = (turn * larger + cofactors / (determinant * larger)) * oneHalf;
  }

  return turn;
}

SmoothedPose poseSmoothed(uint first, uint end)
{
  vec3 position = vec3(0.0);
  mat3 blended = mat3(0.0);
  float scale = 0.0;

  for (uint i = first; i < end; ++i)
  {
    const SmoothedPart part = smoothedPart(i);
    const uvec2 pair = unpackSkinPair(part.jointAndWeight);
    const mat4 joint = jointMatrix(pair.x);
    const mat3 turn = mat3(joint);
    const float weight = skinWeight(pair.y);

    position += vec3(joint * vec4(part.position, weight));
    blended += turn * weight;
    // The blended matrix does not tell how much larger the joints make the point, as blending turns shrinks it
    scale += (length(turn[0]) + length(turn[1]) + length(turn[2])) * weight / 3.0;
  }

  SmoothedPose pose;
  pose.position = position;
  pose.turn = smoothingTurn(blended, scale);
  pose.scale = scale;

  return pose;
}

// With the offset that smoothing took, and how far shape keys move the vertex, which is not smoothed
vec3 smoothedPosition(SmoothedPose pose, vec3 offset, vec3 shape)
{
  return pose.position + pose.turn * (offset + shape) * pose.scale;
}

#endif
