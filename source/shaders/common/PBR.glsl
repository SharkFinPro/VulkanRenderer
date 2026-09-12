// Cook-Torrance metallic-roughness BRDF, matching the glTF material model.
//
// Everything here works in linear space. Textures in this engine are uploaded
// as UNORM rather than SRGB, so colour maps must be decoded on the way in and
// the final result encoded on the way out -- see toLinear/toSrgb below.

#include "Sky.glsl"

const float PI = 3.14159265359;

vec3 toLinear(vec3 srgb)
{
  return pow(srgb, vec3(2.2));
}

vec3 toSrgb(vec3 linear)
{
  return pow(linear, vec3(1.0 / 2.2));
}

// GGX / Trowbridge-Reitz normal distribution.
float distributionGGX(vec3 N, vec3 H, float roughness)
{
  float a = roughness * roughness;
  float a2 = a * a;
  float NdotH = max(dot(N, H), 0.0);
  float denominator = NdotH * NdotH * (a2 - 1.0) + 1.0;

  return a2 / max(PI * denominator * denominator, 1e-7);
}

// Schlick-GGX with the direct-lighting k remapping.
float geometrySchlickGGX(float NdotV, float roughness)
{
  float r = roughness + 1.0;
  float k = (r * r) / 8.0;

  return NdotV / (NdotV * (1.0 - k) + k);
}

float geometrySmith(vec3 N, vec3 V, vec3 L, float roughness)
{
  return geometrySchlickGGX(max(dot(N, V), 0.0), roughness)
       * geometrySchlickGGX(max(dot(N, L), 0.0), roughness);
}

vec3 fresnelSchlick(float cosTheta, vec3 F0)
{
  return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

// Karis' analytic fit to the split-sum environment BRDF, standing in for the
// usual precomputed 2D lookup. Two fewer textures to bind and to keep in step,
// for an error well below what the SH environment below already introduces.
vec3 envBRDFApprox(vec3 F0, float roughness, float NdotV)
{
  const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
  const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);

  vec4 r = roughness * c0 + c1;
  float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;

  vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;

  return F0 * ab.x + ab.y;
}

// The sky the ray tracing miss shader draws, as linear radiance. Its constants
// live in Sky.glsl next to the coefficients projected from them; only the
// evaluation is here, because it needs toLinear.
//
// Below the horizon it mirrors: the camera never looks there, and the diffuse
// term takes its ground from the SH, which models real ground.
vec3 skyRadiance(vec3 direction)
{
  float horizon = pow(1.0 - abs(direction.y), SKY_HORIZON_FALLOFF);

  return toLinear(mix(SKY_ZENITH_COLOUR, SKY_HORIZON_COLOUR, horizon));
}

// Image-based ambient: what the environment actually contributes, projected
// into the spherical harmonics in Sky.glsl.
vec3 iblAmbient(vec3 N, vec3 V, vec3 albedo, float metallic, float roughness)
{
  float NdotV = max(dot(N, V), 0.0);

  vec3 F0 = mix(vec3(0.04), albedo, metallic);

  // Metals have no diffuse response.
  vec3 diffuse = albedo * (1.0 - metallic) * skyIrradiance(N);

  // Split-sum's prefiltered radiance, with no mip chain to prefilter into. Both
  // ends of the roughness range are cheap to evaluate exactly -- a mirror
  // reflects the sky itself, a fully rough surface reflects the cosine
  // convolution the SH already carries -- so this interpolates between them.
  //
  // What that buys is the horizon: the sky's bright band falls off as a sixth
  // power, which nine SH bands cannot represent at all, so without the sharp end
  // every surface returns the same soft wash however polished it is.
  vec3 R = reflect(-V, N);

  vec3 prefiltered = mix(skyRadiance(R) * SKY_RADIANCE_NORMALISATION,
                         skyIrradiance(R),
                         roughness);

  return diffuse + prefiltered * envBRDFApprox(F0, roughness, NdotV);
}

// Must match MAX_CURVATURE in components/assets/textures/GeneratedTextures.cpp,
// which is the curvature the top row of the skin lookup is integrated at.
const float MAX_SKIN_CURVATURE = 120.0;

// Radiance from one punctual light. `radiance` already includes the light's
// colour, intensity and any attenuation; `scattered` is the diffuse response,
// plain N.L for an ordinary surface or the pre-integrated lookup for skin.
vec3 pbrCore(vec3 N, vec3 V, vec3 L, vec3 radiance,
             vec3 albedo, float metallic, float roughness, vec3 scattered)
{
  vec3 H = normalize(V + L);

  float NdotL = dot(N, L);

  // Scattering carries light around the terminator, so a fragment facing
  // slightly away from the light is not necessarily unlit. Only bail out where
  // even the widest profile contributes nothing.
  if (NdotL <= 0.0 && scattered == vec3(0.0))
  {
    return vec3(0.0);
  }

  // Dielectrics reflect ~4% at normal incidence; metals tint reflection with
  // their albedo and have no diffuse response at all.
  vec3 F0 = mix(vec3(0.04), albedo, metallic);

  vec3 F = fresnelSchlick(max(dot(H, V), 0.0), F0);

  vec3 specular = vec3(0.0);
  if (NdotL > 0.0)
  {
    float NDF = distributionGGX(N, H, roughness);
    float G = geometrySmith(N, V, L, roughness);

    specular = (NDF * G * F) / max(4.0 * max(dot(N, V), 0.0) * NdotL, 1e-7);
    specular *= NdotL;
  }

  vec3 diffuse = (vec3(1.0) - F) * (1.0 - metallic) * albedo / PI * scattered;

  return (diffuse + specular) * radiance;
}

// Narkowicz's ACES approximation. Compresses out-of-range lighting into a
// displayable curve, which matters here because the colour target is 8-bit and
// PBR highlights routinely exceed 1.0.
vec3 tonemapACES(vec3 colour)
{
  const float a = 2.51;
  const float b = 0.03;
  const float c = 2.43;
  const float d = 0.59;
  const float e = 0.14;

  return clamp((colour * (a * colour + b)) / (colour * (c * colour + d) + e), 0.0, 1.0);
}

// Builds a world-space normal from a tangent-space normal map sample.
vec3 applyNormalMap(vec3 sampledNormal, vec3 N, vec4 tangent)
{
  vec3 T = normalize(tangent.xyz - N * dot(N, tangent.xyz));
  vec3 B = cross(N, T) * tangent.w;

  vec3 tangentNormal = sampledNormal * 2.0 - 1.0;

  return normalize(mat3(T, B, N) * tangentNormal);
}

// Ordinary opaque surface: Lambert diffuse, no subsurface term. Used by the ray
// tracing hit shader, which has no skin lookup bound.
vec3 pbrDirect(vec3 N, vec3 V, vec3 L, vec3 radiance,
               vec3 albedo, float metallic, float roughness)
{
  return pbrCore(N, V, L, radiance, albedo, metallic, roughness,
                 vec3(max(dot(N, L), 0.0)));
}

// Skin. `wrapped` is the pre-integrated lookup already sampled by the caller,
// via skinLutCoord() below; it replaces N.L, carrying light past the terminator.
// It already folds in the falloff, so unlike the Lambert branch it must not be
// multiplied by N.L again.
//
// The sampler is deliberately *not* a parameter. The ray tracing hit shader
// reads its textures out of a bindless array with nonuniformEXT, and that
// qualifier does not reliably survive being passed into a function -- doing so
// took the GPU down rather than producing a validation error.
vec3 pbrDirectSkin(vec3 N, vec3 V, vec3 L, vec3 radiance,
                   vec3 albedo, float metallic, float roughness,
                   vec3 wrapped, float subsurface)
{
  vec3 lambert = vec3(max(dot(N, L), 0.0));

  return pbrCore(N, V, L, radiance, albedo, metallic, roughness,
                 mix(lambert, wrapped, subsurface));
}

// Where to sample the skin lookup for this light direction and curvature.
vec2 skinLutCoord(vec3 N, vec3 L, float curvature)
{
  return vec2(dot(N, L) * 0.5 + 0.5, curvature);
}
