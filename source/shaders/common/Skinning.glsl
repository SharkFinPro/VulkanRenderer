// Dual quaternion skinning.
//
// Linear blend skinning averages the bone matrices themselves, which pulls a
// blended vertex toward the straight line between its two bone poses. At a bent
// elbow or a twisted wrist that shortcut shows up as a collapsed, deflating
// joint -- the "candy wrapper" artifact. Blending rigid transforms as dual
// quaternions and renormalising keeps the result a rotation, so the surface
// sweeps around the joint instead of cutting across it.
//
// Requires a rigid palette: rotation and translation only, no scale.

// Metres of displacement at full response and a fully closed joint.
const float FLEX_DISPLACEMENT = 0.016;

struct DualQuaternion {
  vec4 real;
  vec4 dual;
  // x: radians this bone has rotated away from its bind pose.
  vec4 params;
};

// Each consumer names its own slot before including this, so the maths has one
// definition without the bindings being shared. There is deliberately no
// default: a shader that forgets to define these should fail to compile rather
// than silently bind whatever happens to sit at some fixed slot.
#if !defined(SKINNING_PALETTE_SET) || !defined(SKINNING_PALETTE_BINDING)
#error "define SKINNING_PALETTE_SET and SKINNING_PALETTE_BINDING before including Skinning.glsl"
#endif

layout(set = SKINNING_PALETTE_SET, binding = SKINNING_PALETTE_BINDING) readonly buffer BonePalette {
  DualQuaternion bones[];
};

// Blends this vertex's influences into one rigid transform. A vertex with no
// influences belongs to an unskinned submesh sharing the pipeline, and gets the
// identity -- which leaves it in bind pose, where it belongs.
DualQuaternion blendSkin(uvec4 boneIds, vec4 boneWeights)
{
  DualQuaternion identity = DualQuaternion(vec4(0.0, 0.0, 0.0, 1.0), vec4(0.0), vec4(0.0));

  float total = boneWeights.x + boneWeights.y + boneWeights.z + boneWeights.w;
  if (total <= 0.0)
  {
    return identity;
  }

  vec4 weights = boneWeights / total;

  // q and -q are the same rotation, so a blend mixing both signs interpolates
  // the long way round and folds the joint inside out. Flipping every bone into
  // the same hemisphere as the first avoids it.
  vec4 pivot = bones[boneIds[0]].real;

  vec4 real = vec4(0.0);
  vec4 dual = vec4(0.0);

  for (int i = 0; i < 4; i++)
  {
    if (weights[i] <= 0.0)
    {
      continue;
    }

    vec4 boneReal = bones[boneIds[i]].real;
    vec4 boneDual = bones[boneIds[i]].dual;

    if (dot(pivot, boneReal) < 0.0)
    {
      boneReal = -boneReal;
      boneDual = -boneDual;
    }

    real += weights[i] * boneReal;
    dual += weights[i] * boneDual;
  }

  float magnitude = length(real);
  if (magnitude < 1e-8)
  {
    return identity;
  }

  return DualQuaternion(real / magnitude, dual / magnitude, vec4(0.0));
}

vec3 skinPosition(DualQuaternion skin, vec3 position)
{
  vec3 rotation = skin.real.xyz;
  float scalar = skin.real.w;

  return position
    + 2.0 * cross(rotation, cross(rotation, position) + scalar * position)
    + 2.0 * (scalar * skin.dual.xyz - skin.dual.w * rotation + cross(rotation, skin.dual.xyz));
}

// Directions ignore the dual part: only the rotation applies to a normal or
// tangent.
vec3 skinDirection(DualQuaternion skin, vec3 direction)
{
  vec3 rotation = skin.real.xyz;
  float scalar = skin.real.w;

  return direction + 2.0 * cross(rotation, cross(rotation, direction) + scalar * direction);
}

// How far this vertex's joints have closed, weighted the same way the skinning
// itself is, so the response fades out exactly where the influence does.
float blendFlex(uvec4 boneIds, vec4 boneWeights)
{
  float total = boneWeights.x + boneWeights.y + boneWeights.z + boneWeights.w;
  if (total <= 0.0)
  {
    return 0.0;
  }

  float flex = 0.0;
  for (int i = 0; i < 4; i++)
  {
    flex += boneWeights[i] * bones[boneIds[i]].params.x;
  }

  return flex / total;
}

// Muscle bulge and skin fold. `response` is the baked signed weight: positive
// on a muscle belly, negative inside a crease. Rigid skinning alone cannot do
// this -- it moves the surface with the bones and nothing else, so a bent elbow
// keeps exactly the silhouette it had straight.
vec3 applyFlex(vec3 position, vec3 normal, float response, float flex)
{
  // Saturates by a right angle: past that a joint is fully closed and the skin
  // stops gathering any further.
  float closed = sin(clamp(flex, 0.0, 1.5707963));

  return position + normal * response * closed * FLEX_DISPLACEMENT;
}
