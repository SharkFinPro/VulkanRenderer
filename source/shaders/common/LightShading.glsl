// The shading of one light from plain values, in the units of LightUnits.glsl: no light structs and no resources.
// Written in the subset GLSL and GLM share (vec3 and float functions, no swizzles, inout or layout), so the lightShading
// check compiles this file as C++.
#ifndef VKE_LIGHT_SHADING_GLSL
#define VKE_LIGHT_SHADING_GLSL

vec3 getStandardAmbient(float lightAmbient, vec3 color)
{
  return lightAmbient * color;
}

// lightDir points from the fragment toward the light, normalized
vec3 getDiffuseFromDirection(vec3 lightDir, float lightDiffuse, vec3 normal, vec3 color)
{
  float d = max(dot(normal, lightDir), 0.0f);

  return lightDiffuse * d * color;
}

// The highlight's strength without any color; combineLight applies the light's
vec3 getSpecularFromDirection(vec3 lightDir, float lightSpecular, vec3 viewerPosition, vec3 fragPos, vec3 normal,
                              float shininess)
{
  vec3 specular = vec3(0.0f);

  float d = max(dot(normal, lightDir), 0.0f);
  if (d > 0.0f) // only do specular if the light can see the point
  {
    vec3 viewDir = normalize(viewerPosition - fragPos);
    vec3 reflectDir = normalize(reflect(-lightDir, normal));
    float cosphi = dot(viewDir, reflectDir);

    if (cosphi > 0.0f)
    {
      specular = vec3(pow(cosphi, shininess) * lightSpecular);
    }
  }

  return specular;
}

// What one light adds to a surface. The only place the light's color and attenuation are applied, so every lit,
// shadowed and unlit result goes through it. litFraction is 1 when lit, 0 when shadowed, and between on a shadow edge.
vec3 combineLight(vec3 ambient, vec3 diffuse, vec3 specular, float litFraction, vec3 lightColor, float attenuation)
{
  return (ambient + litFraction * (diffuse + specular)) * lightColor * attenuation;
}

// What a light adds where only its ambient reaches: shadowed, facing away or outside a spotlight's cone
vec3 ambientLight(float lightAmbient, vec3 color, vec3 lightColor, float attenuation)
{
  return combineLight(getStandardAmbient(lightAmbient, color), vec3(0.0f), vec3(0.0f), 0.0f, lightColor, attenuation);
}

#endif
