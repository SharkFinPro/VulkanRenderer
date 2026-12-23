#ifndef VKE_RAY_CONE_GLSL
#define VKE_RAY_CONE_GLSL

// The cone a pixel's ray carries through the scene, from which the hit shaders take texture gradients. Its width is the
// pixel's footprint across the ray; a flat mirror leaves it growing as along the unfolded straight path, while curved
// mirrors and glass would change its spread, which is not modeled. Written in the subset GLSL and GLM share, which the
// rayCone check compiles.

// Grazing angles stretch the footprint without bound, so the cosine stops here
const float minGrazingCosine = 0.01;

// Raster's pixel is 2 / (|projection[1][1]| * height) wide per unit of view depth, not of distance along the ray.
float raySpread(const float projectionScale, const float height, const float depthPerUnitDistance)
{
  return 2.0 / (abs(projectionScale) * height) * depthPerUnitDistance;
}

float coneWidthAt(const float width, const float spread, const float rayDistance)
{
  return width + spread * rayDistance;
}

// The cone cuts a surface in an ellipse. This is its short axis, in the surface's plane across the ray, for a unit ray
// direction and unit normal. Any axis of the plane does where the ray meets it head on.
vec3 coneAcrossAxis(const vec3 direction, const vec3 normal, const float width)
{
  vec3 across = cross(direction, normal);

  if (length(across) < 0.0001)
  {
    across = cross(normal, abs(normal.x) < 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0));
  }

  return normalize(across) * width;
}

// The ellipse's long axis, along the ray's projection on the surface, stretched by the grazing angle
vec3 coneAlongAxis(const vec3 direction, const vec3 normal, const float width)
{
  const vec3 along = cross(normal, coneAcrossAxis(direction, normal, 1.0));

  return along * (width / max(abs(dot(direction, normal)), minGrazingCosine));
}

// How far the texture coordinate moves along a world vector in the triangle's plane: the vector's barycentrics over the
// edges, applied to the edges' texture coordinates. 0 for a degenerate triangle.
vec2 footprintGradient(const vec3 axis, const vec3 edge1, const vec3 edge2, const vec2 uvEdge1, const vec2 uvEdge2)
{
  const vec3 area = cross(edge1, edge2);
  const float areaSquared = dot(area, area);

  if (areaSquared <= 0.0000000001 * dot(edge1, edge1) * dot(edge2, edge2))
  {
    return vec2(0.0);
  }

  const float b1 = dot(cross(axis, edge2), area) / areaSquared;
  const float b2 = dot(cross(edge1, axis), area) / areaSquared;

  return uvEdge1 * b1 + uvEdge2 * b2;
}

#endif
