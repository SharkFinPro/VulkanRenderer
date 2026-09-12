#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require
#include "../common/Lighting.glsl"
#include "../common/PBR.glsl"
#include "../common/Shadows.glsl"

// Metallic-roughness PBR with tangent-space normal mapping. Shares the lighting
// and shadow-map set with objects.frag so both can be used interchangeably.

layout(set = 0, binding = 1) uniform sampler2D baseColorSampler;
layout(set = 0, binding = 2) uniform sampler2D normalSampler;
layout(set = 0, binding = 3) uniform sampler2D metallicRoughnessSampler;

layout(set = 0, binding = 6) uniform Material {
  vec4 baseColorFactor;
  float metallicFactor;
  float roughnessFactor;
  float subsurfaceStrength;
} material;

layout(set = 0, binding = 7) uniform sampler2D skinLut;

layout(set = 1, binding = 0) uniform PointLightsMetadata {
  int numPointLights;
  int numSpotLights;
};

layout(set = 1, binding = 1) readonly buffer PointLights {
  PointLight pointLights[];
};

layout(set = 1, binding = 2) readonly buffer SpotLights {
  SpotLight spotLights[];
};

layout(set = 1, binding = 3) uniform Camera {
  vec3 position;
} camera;

layout(set = 1, binding = 4) uniform sampler2DShadow[] spotLightShadowMaps;

layout(set = 1, binding = 5) uniform samplerCubeShadow[] pointLightShadowMaps;

layout(location = 0) in vec3 fragPos;
layout(location = 1) in vec2 fragTexCoord;
layout(location = 2) in vec3 fragNormal;
layout(location = 3) in vec4 fragTangent;
layout(location = 4) in float fragOcclusion;

layout(location = 0) out vec4 outColor;

// A posed vertex arrives with its normal already measured from the posed
// surface by shaders/compute/SmoothNormals.comp, so there is nothing to
// reconstruct here -- and the ray traced path reads that same buffer.

void main()
{
  // Base colour is authored in sRGB; the maps below are data, not colour, so
  // they are sampled raw.
  vec4 baseColorSample = texture(baseColorSampler, fragTexCoord);
  vec3 albedo = toLinear(baseColorSample.rgb) * toLinear(material.baseColorFactor.rgb);

  // Baked vertex occlusion times the map's occlusion channel. Creases receive
  // less indirect light than open surfaces; without this every armpit and neck
  // fold takes full ambient and the whole figure reads as flat.
  vec3 orm = texture(metallicRoughnessSampler, fragTexCoord).rgb;
  float occlusion = orm.r * clamp(fragOcclusion, 0.0, 1.0);
  float roughness = clamp(orm.g * material.roughnessFactor, 0.04, 1.0);
  float metallic = clamp(orm.b * material.metallicFactor, 0.0, 1.0);

  vec3 N = applyNormalMap(texture(normalSampler, fragTexCoord).rgb,
                          normalize(fragNormal), fragTangent);

  vec3 V = normalize(camera.position - fragPos);

  // Surface curvature drives how far light spreads before it leaves the skin,
  // so it selects a row of the pre-integrated lookup. Taken from screen-space
  // derivatives, which is what makes this practical: no per-vertex curvature
  // needs baking, at the cost of some noise on silhouettes.
  float curvature = 0.0;
  if (material.subsurfaceStrength > 0.0)
  {
    curvature = clamp(length(fwidth(N)) / max(length(fwidth(fragPos)), 1e-5)
                      / MAX_SKIN_CURVATURE, 0.0, 1.0);
  }

  vec3 ambient = iblAmbient(N, V, albedo, metallic, roughness);

  // One rotation for the whole fragment: every light's filter reuses it, which
  // costs nothing and keeps the dither from correlating between lights.
  float shadowAngle = shadowRotation(gl_FragCoord.xy);

  vec3 colour = vec3(0.0);

  for (int i = 0; i < numPointLights; i++)
  {
    PointLight light = pointLights[i];

    vec3 L = normalize(light.position - fragPos);

    // Sampled from a point lifted off the surface rather than from the surface
    // itself -- see shadowNormalOffset. The cube map stores distance from the
    // light, so the reference has to be measured from that same lifted point.
    vec3 shadowPos = shadowNormalOffset(fragPos, N, L, SHADOW_FILTER_RADIUS);

    vec3 fragToLight = light.position - shadowPos;
    fragToLight.xz *= -1.0;

    float ref = length(fragToLight) / 100.0;

    // Offsetting the lookup *direction* sideways by d moves where the ray from
    // the light lands by about d at the receiver, so the disc radius is already
    // in world units and needs no projection.
    vec3 u, v;
    shadowBasis(fragToLight, u, v);

    float shadow = 0.0;
    for (int s = 0; s < SHADOW_SAMPLES; s++)
    {
      vec2 disc = shadowDiscOffset(s, SHADOW_SAMPLES, shadowAngle) * SHADOW_FILTER_RADIUS;

      shadow += texture(pointLightShadowMaps[nonuniformEXT(i)],
                        vec4(fragToLight + u * disc.x + v * disc.y, ref));
    }
    shadow /= float(SHADOW_SAMPLES);

    // Ambient stands in for the bounce light this renderer has no GI for, so it
    // is applied whether or not the fragment is shadowed. albedo is already
    // folded into the IBL term.
    colour += light.ambient * light.color * ambient * occlusion;

    if (shadow > 0.0)
    {
      vec3 radiance = light.color * light.diffuse;

      colour += shadow * pbrDirectSkin(N, V, L, radiance, albedo, metallic, roughness,
                                       texture(skinLut, skinLutCoord(N, L, curvature)).rgb,
                                       material.subsurfaceStrength);
    }
  }

  for (int i = 0; i < numSpotLights; i++)
  {
    SpotLight light = spotLights[i];

    vec3 L = normalize(light.position - fragPos);

    vec3 shadowPos = shadowNormalOffset(fragPos, N, L, SHADOW_FILTER_RADIUS);

    vec4 fragPosLightSpace = light.lightViewProjection * vec4(shadowPos, 1.0);
    vec3 projCoords = fragPosLightSpace.xyz / fragPosLightSpace.w;
    projCoords.xy = projCoords.xy * 0.5 + 0.5;
    projCoords.z -= 0.0001;

    // Texel space here rather than world space: the normal offset above still
    // does the geometric work, but a texel of a projective map covers more
    // ground the further down the cone it lands, so the two only match roughly.
    vec2 texelSize = 1.0 / vec2(textureSize(spotLightShadowMaps[nonuniformEXT(i)], 0));

    float shadow = 0.0;
    for (int s = 0; s < SHADOW_SAMPLES; s++)
    {
      vec2 disc = shadowDiscOffset(s, SHADOW_SAMPLES, shadowAngle) * SHADOW_FILTER_TEXELS * texelSize;

      shadow += texture(spotLightShadowMaps[nonuniformEXT(i)],
                        vec3(projCoords.xy + disc, projCoords.z));
    }
    shadow /= float(SHADOW_SAMPLES);

    colour += light.ambient * light.color * ambient * occlusion;

    // The cone edge stays a hard test: it is the light's own shape, not a
    // shadow, and softening it is a separate decision from softening these.
    if (shadow > 0.0 && isInSpotlight(light, fragPos))
    {
      vec3 radiance = light.color * light.diffuse;

      colour += shadow * pbrDirectSkin(N, V, L, radiance, albedo, metallic, roughness,
                                       texture(skinLut, skinLutCoord(N, L, curvature)).rgb,
                                       material.subsurfaceStrength);
    }
  }

  outColor = vec4(toSrgb(tonemapACES(colour)), baseColorSample.a);
}
