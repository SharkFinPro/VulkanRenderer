// The body of Particle.frag and its fogged variants
#include "ParticleParams.glsl"

#ifdef VKE_FOGGED
#include "../post/FogSample.glsl"
#endif

layout(set = 0, binding = 5) uniform sampler2D spriteTexture;

layout(location = 0) in vec2 fragUv;
layout(location = 1) in vec4 fragColor;
layout(location = 2) in vec2 fragSpriteUv;
layout(location = 3) flat in vec4 fragSpriteCell;

layout(location = 0) out vec4 outColor;

// The sprite texture at the particle's flipbook frame, or a soft round sprite
void shadeSprite()
{
  if (hasFlag(PARTICLE_FLAG_TEXTURED))
  {
    if (params.sprite.x * params.sprite.y > 1.0)
    {
      // Keep every tap inside the frame's cell so neighboring frames do not bleed in. Isotropic on purpose:
      // anisotropic taps would spread past the cell along the major axis.
      float lod = clamp(textureQueryLod(spriteTexture, fragSpriteUv).y, 0.0,
                        flipbookMaxLod(vec2(textureSize(spriteTexture, 0))));
      vec2 levelSize = vec2(textureSize(spriteTexture, int(ceil(lod))));

      outColor = textureLod(spriteTexture, flipbookUv(fragSpriteUv, fragSpriteCell, levelSize), lod) * fragColor;
    }
    else
    {
      outColor = texture(spriteTexture, fragSpriteUv) * fragColor;
    }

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

void main()
{
  shadeSprite();

#ifdef VKE_FOG_ADDITIVE
  outColor.rgb = fogAddedColor(outColor.rgb, fogToFragment(gl_FragCoord.z));
#elif defined(VKE_FOGGED)
  outColor.rgb = fogBlendedColor(outColor.rgb, fogToFragment(gl_FragCoord.z));
#endif
}
