// The curtain's displacement, shared by Curtain.vert and VelocityCurtain.vert so the prepass places a curtain where the
// main pass draws it. Both pipelines push the same leading floats.
layout(push_constant) uniform CurtainPC {
  float amplitude;
  float period;
  float shininess;
} pc;

const float PI = 3.14;
const float Y0 = 5;

vec3 curtainPosition(vec3 position)
{
  position.z = pc.amplitude * (Y0 - position.y) * sin ( 2. * PI * position.x * pc.period);

  return position;
}
