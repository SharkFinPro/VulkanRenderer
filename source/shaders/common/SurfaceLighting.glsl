// The light a surface receives from every light, which the object and volume surface shaders and the deferred lighting
// pass share, so that forward and deferred views light alike. Include after SceneLighting.glsl and LightWalk.glsl.

// In each function position is the world space point lit, seen through pixel, whose light tile is walked. normal says
// which lights the surface faces and shades it (it need not be of unit length); shadowNormal is the unit one the shadow
// lookups move along. Each adds its kind of light to result, so the terms are summed one after another.

vec3 pointLighting(vec3 result, vec3 position, uvec2 pixel, vec3 albedo, vec3 specColor, vec3 normal, vec3 shadowNormal)
{

  LightWalk points = pointLightWalkAt(pixel, position);

  for (int i = nextLight(points); i >= 0; i = nextLight(points))
  {
    // Decides the picture: the walk can hold lights that do not reach this point
    float attenuation = lightAttenuation(pointLights[i].range, pointLights[i].position, position);
    if (attenuation <= 0.0)
    {
      continue;
    }

    PointLight light = pointLights[i];

    float shadow = facesLight(normal, position, light.position) ? pointLightShadow(i, position, shadowNormal) : 0.0;

    // The shadow is a fraction, so the edge of a shadow blends from the shadowed result to the lit one
    result += shadow > 0.0
      ? SpecularMapPointLightAffect(light, albedo, specColor, normal, position, camera.position, 32, shadow)
      : ambientLight(light.ambient, albedo, light.color, attenuation);
  }

  return result;
}

vec3 spotLighting(vec3 result, vec3 position, uvec2 pixel, vec3 albedo, vec3 specColor, vec3 normal, vec3 shadowNormal)
{

  LightWalk spots = spotLightWalkAt(pixel, position);

  for (int i = nextLight(spots); i >= 0; i = nextLight(spots))
  {
    float attenuation = lightAttenuation(spotLights[i].range, spotLights[i].position, position);
    if (attenuation <= 0.0)
    {
      continue;
    }

    // Outside the cone the light adds only its ambient whatever the shadow, so skip the lookup there
    float shadow = !facesLight(normal, position, spotLights[i].position) ? 0.0
                 : !isInSpotlight(spotLights[i], position)               ? 1.0
                                                                          : spotLightShadow(i, position, shadowNormal);

    result += shadow > 0.0
      ? SpecularMapSpotLightAffect(spotLights[i], albedo, specColor, normal, position, camera.position, 32, shadow)
      : ambientLight(spotLights[i].ambient, albedo, spotLights[i].color, attenuation);
  }

  return result;
}

vec3 directionalLighting(vec3 result, vec3 position, vec3 albedo, vec3 specColor, vec3 normal, vec3 shadowNormal)
{
  for (int i = 0; i < numDirectionalLights; i++)
  {
    DirectionalLight light = directionalLights[i];
    if (!lightsView(light.viewMask, camera.viewMask))
    {
      continue;
    }

    float shadow = facesDirectionalLight(normal, light.direction)
      ? directionalLightShadow(i, position, shadowNormal)
      : 0.0;

    result += shadow > 0.0
      ? SpecularMapDirectionalLightAffect(light, albedo, specColor, normal, position, camera.position, 32, shadow)
      : ambientLight(light.ambient, albedo, light.color, 1.0);
  }

  return result;
}

vec3 surfaceLighting(vec3 position, uvec2 pixel, vec3 albedo, vec3 specColor, vec3 normal, vec3 shadowNormal)
{
  vec3 result = pointLighting(vec3(0), position, pixel, albedo, specColor, normal, shadowNormal);
  result = spotLighting(result, position, pixel, albedo, specColor, normal, shadowNormal);

  return directionalLighting(result, position, albedo, specColor, normal, shadowNormal);
}
