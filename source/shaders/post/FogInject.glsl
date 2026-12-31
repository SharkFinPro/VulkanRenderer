// The fog's inject pass, shared by FogInject.comp (shadows from the maps) and FogInjectTraced.comp (from ray queries).
// Before the include, the includer includes ../common/SceneLighting.glsl, ../common/LightWalk.glsl and Fog.glsl and
// defines the share of a light no shadow takes at a froxel's sample point (1 lit, 0 hidden), toLight being the unit
// vector to the light:
//   float fogPointLightLit(int i, vec3 position, vec3 toLight, float lightDistance)
//   float fogSpotLightLit(int i, vec3 position, vec3 toLight, float lightDistance)
//   float fogDirectionalLightLit(int i, vec3 position, vec3 toLight)

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = FOG_SET, binding = 1, rgba16f) uniform writeonly image3D scatteringImage;

// What a light of this color and diffuse intensity scatters toward the eye, per unit of scattering coefficient
vec3 scatteredLight(vec3 color, float diffuse, vec3 toLight, vec3 viewDirection)
{
  float phase = henyeyGreenstein(dot(viewDirection, toLight), fog.albedoAnisotropy.w);

  return color * (diffuse * LIGHT_IRRADIANCE_PER_INTENSITY * phase);
}

// pixel is the one position is seen through, whose light tile holds the lights that can reach it
vec3 pointLightScattering(uvec2 pixel, vec3 position, vec3 viewDirection)
{
  vec3 sum = vec3(0.0);
  LightWalk walk = pointLightWalkAt(pixel, position);

  for (int i = nextLight(walk); i >= 0; i = nextLight(walk))
  {
    float attenuation = lightAttenuation(pointLights[i].range, pointLights[i].position, position);

    if (attenuation <= 0.0)
    {
      continue;
    }

    vec3 offset = pointLights[i].position - position;
    float lightDistance = length(offset);
    vec3 toLight = offset / max(lightDistance, 1e-4);

    sum += scatteredLight(pointLights[i].color, pointLights[i].diffuse, toLight, viewDirection)
      * (attenuation * fogPointLightLit(i, position, toLight, lightDistance));
  }

  return sum;
}

// Outside its cone a spot light gives a surface only its ambient, which the sky's ambient stands for here
vec3 spotLightScattering(uvec2 pixel, vec3 position, vec3 viewDirection)
{
  vec3 sum = vec3(0.0);
  LightWalk walk = spotLightWalkAt(pixel, position);

  for (int i = nextLight(walk); i >= 0; i = nextLight(walk))
  {
    if (!isInSpotlight(spotLights[i], position))
    {
      continue;
    }

    float attenuation = lightAttenuation(spotLights[i].range, spotLights[i].position, position);

    if (attenuation <= 0.0)
    {
      continue;
    }

    vec3 offset = spotLights[i].position - position;
    float lightDistance = length(offset);
    vec3 toLight = offset / max(lightDistance, 1e-4);

    sum += scatteredLight(spotLights[i].color, spotLights[i].diffuse, toLight, viewDirection)
      * (attenuation * fogSpotLightLit(i, position, toLight, lightDistance));
  }

  return sum;
}

vec3 directionalLightScattering(vec3 position, vec3 viewDirection)
{
  vec3 sum = vec3(0.0);

  for (int i = 0; i < numDirectionalLights; i++)
  {
    if (!lightsView(directionalLights[i].viewMask, camera.viewMask))
    {
      continue;
    }

    vec3 toLight = -directionalLights[i].direction;

    sum += scatteredLight(directionalLights[i].color, directionalLights[i].diffuse, toLight, viewDirection)
      * fogDirectionalLightLit(i, position, toLight);
  }

  return sum;
}

void main()
{
  ivec3 size = imageSize(scatteringImage);
  ivec3 froxel = ivec3(gl_GlobalInvocationID);

  if (any(greaterThanEqual(froxel, size)))
  {
    return;
  }

  vec2 uv = (vec2(froxel.xy) + 0.5) / vec2(size.xy);
  vec3 direction = fogViewDirection(uv);
  vec3 viewDirection = normalize(mat3(fog.inverseView) * direction);
  uvec2 pixel = lightTilePixel(camera.lightTileBase, direction);
  vec3 position = fog.inverseView[3].xyz + viewDirection * fogSliceDistance(float(froxel.z) + 0.5);

  float extinction = fogHeightDensity(position.y);
  vec3 scattering = fog.albedoAnisotropy.rgb * extinction;

  vec3 light = fog.ambient.rgb;
  light += pointLightScattering(pixel, position, viewDirection);
  light += spotLightScattering(pixel, position, viewDirection);
  light += directionalLightScattering(position, viewDirection);

  imageStore(scatteringImage, froxel, vec4(light * scattering, extinction));
}
