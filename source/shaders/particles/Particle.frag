#version 450
#extension GL_GOOGLE_include_directive : require
#include "ParticleParams.glsl"

layout(set = 0, binding = 5) uniform sampler2D spriteTexture;

layout(location = 0) in vec2 fragUv;
layout(location = 1) in vec4 fragColor;
layout(location = 2) in vec2 fragSpriteUv;

layout(location = 0) out vec4 outColor;

// The sprite texture at the particle's flipbook frame, or a soft round sprite
void main()
{
  if (hasFlag(PARTICLE_FLAG_TEXTURED))
  {
    outColor = texture(spriteTexture, fragSpriteUv) * fragColor;

    return;
  }

  float r = length(fragUv);

  if (r > 1.0)
  {
    discard;
  }

  float alpha = fragColor.a * (1.0 - smoothstep(0.5, 1.0, r));

  outColor = vec4(fragColor.rgb, alpha);
}
