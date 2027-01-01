#version 450
#extension GL_GOOGLE_include_directive : require
#include "ParticleParams.glsl"
#include "../common/SceneColor.glsl"

layout(set = 1, binding = 0) uniform Camera {
  mat4 view;
  mat4 proj;
  uint sorted; // 0 while the views do not sort: the lists then hold nothing current
} camera;

// The frame's particles and the step's alive list: one instance per live particle (an indirect draw)
layout(std430, set = 0, binding = 2) readonly buffer Particles {
  Particle particles[];
};

layout(std430, set = 0, binding = 4) readonly buffer Indices {
  uint indices[];
};

// The view's order of the live particles: entries of key and slot, farthest first (ParticleSort.comp)
layout(std430, set = 0, binding = 6) readonly buffer Sorted {
  uvec2 sorted[];
};

layout(location = 0) out vec2 fragUv;
layout(location = 1) out vec4 fragColor;
layout(location = 2) out vec2 fragSpriteUv;
layout(location = 3) flat out vec4 fragSpriteCell;

const vec2 CORNERS[6] = vec2[](
  vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
  vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0)
);

void main()
{
  vec2 corner = CORNERS[gl_VertexIndex];

  uint slot = hasFlag(PARTICLE_FLAG_SORTED) && camera.sorted != 0u ? sorted[gl_InstanceIndex].y
                                                                   : indices[params.spawn.x + gl_InstanceIndex];

  Particle p = particles[slot];

  fragUv = corner;
  uint frame = flipbookFrame(p.positionAge.w, p.velocityLifetime.w);

  fragSpriteUv = spriteUv(corner, frame);
  fragSpriteCell = flipbookCell(frame);

  float t = p.positionAge.w / p.velocityLifetime.w;
  float size = p.sizeRotationSpin.x * evaluateSizeCurve(t);

  vec3 center = hasFlag(PARTICLE_FLAG_LOCAL_SPACE)
    ? (params.model * vec4(p.positionAge.xyz, 1.0)).xyz
    : p.positionAge.xyz;

  // The motion the simulation applies: the stored velocity scaled by the speed curve (stepMotion in Particle.comp)
  vec3 velocity = p.velocityLifetime.xyz * evaluateSpeedCurve(clamp(t, 0.0, 1.0));

  if (hasFlag(PARTICLE_FLAG_LOCAL_SPACE))
  {
    velocity = mat3(params.model) * velocity;
  }

  vec4 viewPos = vec4(cornerViewPosition(camera.view, center, velocity, size, p.sizeRotationSpin.y, corner), 1.0);

  gl_Position = camera.proj * viewPos;
  // The keys mix in the values they are given in, as an artist sees them
  vec4 color = evaluateGradient(t);
  fragColor = vec4(sceneColor(color.rgb), color.a);
}
