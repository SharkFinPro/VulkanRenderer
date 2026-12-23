// The curtain's displacement, shared by Curtain.vert and VelocityCurtain.vert so the prepass places a curtain where the
// main pass draws it. Both pipelines push the same leading floats.
layout(push_constant) uniform CurtainPC {
  float amplitude;
  float period;
  float shininess;
} pc;

#include "CurtainWave.glsl"

vec3 curtainPosition(vec3 position)
{
  position.z = curtainWave(position, pc.amplitude, pc.period);

  return position;
}
