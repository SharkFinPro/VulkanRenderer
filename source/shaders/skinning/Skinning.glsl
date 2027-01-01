#ifndef VKE_SKINNING_GLSL
#define VKE_SKINNING_GLSL

// Linear blend skinning, as skinVertex in RigSkin.cpp does it. In the subset GLSL and GLM share: the riggedModelImport
// check compiles it as C++ and compares the two. Who includes it defines mat4 jointMatrix(uint joint) first.

// Two of a SkinVertex's 16-bit joints or weights, the first in the low half
uvec2 unpackSkinPair(uint pair)
{
  return uvec2(pair & 0xffffu, pair >> 16);
}

// The share of the vertex a weight is; 65535 is s_skinWeightOne
float skinWeight(uint weight)
{
  return float(weight) / 65535.0;
}

// What two of the vertex's joints give it
mat4 blendSkinPair(uint jointPair, uint weightPair)
{
  const uvec2 joints = unpackSkinPair(jointPair);
  const uvec2 weights = unpackSkinPair(weightPair);

  return jointMatrix(joints.x) * skinWeight(weights.x) + jointMatrix(joints.y) * skinWeight(weights.y);
}

// From the two words of joints and of weights of a SkinVertex
mat4 blendSkin(uvec2 joints, uvec2 weights)
{
  const mat4 strongest = blendSkinPair(joints.x, weights.x);

  // The strongest come first, so most vertices have nothing in the second pair
  return weights.y != 0u ? strongest + blendSkinPair(joints.y, weights.y) : strongest;
}

vec3 skinPosition(mat4 blended, vec3 position)
{
  return vec3(blended * vec4(position, 1.0));
}

// By the cofactors, which a matrix that flattens the mesh has too. Up where nothing is left of the normal.
vec3 skinNormal(mat3 blended, vec3 normal)
{
  const mat3 cofactors = mat3(cross(blended[1], blended[2]), cross(blended[2], blended[0]),
                              cross(blended[0], blended[1]));
  const vec3 turned = dot(blended[0], cofactors[0]) < 0.0 ? -(cofactors * normal) : cofactors * normal;
  const float lengthSquared = dot(turned, turned);

  return lengthSquared > 0.0 ? turned * inversesqrt(lengthSquared) : vec3(0.0, 1.0, 0.0);
}

#endif
