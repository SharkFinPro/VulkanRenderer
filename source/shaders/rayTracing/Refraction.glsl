#ifndef VKE_REFRACTION_GLSL
#define VKE_REFRACTION_GLSL

// How a ray bends at a surface of a glass object. Written in what GLSL and GLM share: the refraction check compiles
// this file as C++.

// How far from a glass surface its rays start, see glassRayOrigin
const float glassRayOffset = 0.001;

struct Bend {
  vec3 direction;
  // Whether the ray goes on inside the glass, where it must see back faces to find its way out
  bool insideGlass;
};

// The index of the side the ray comes from over the index of the side it heads into, against air. An index of 0 or
// less has no meaning and bends nothing.
float relativeIndex(const float indexOfRefraction, const bool entering)
{
  float index = indexOfRefraction > 0.0 ? indexOfRefraction : 1.0;

  return entering ? 1.0 / index : index;
}

// False past the critical angle, where all light is reflected
bool canRefract(const float cosIncident, const float eta)
{
  return 1.0 - eta * eta * (1.0 - cosIncident * cosIncident) >= 0.0;
}

// direction and normal are unit vectors; the normal may point to either side
Bend bendAtSurface(const vec3 direction, const vec3 normal, const float indexOfRefraction, const bool entering)
{
  // A smooth normal can face away from a ray that grazes the triangle, so this does not rely on the hit kind
  vec3 facing = dot(direction, normal) > 0.0 ? -normal : normal;
  float eta = relativeIndex(indexOfRefraction, entering);

  Bend bend;

  if (canRefract(dot(direction, facing), eta))
  {
    bend.direction = refract(direction, facing, eta);
    bend.insideGlass = entering;
  }
  else
  {
    bend.direction = reflect(direction, facing);
    bend.insideGlass = !entering;
  }

  return bend;
}

// A two-sided object is a sheet with no inside, so refraction only lets the ray through: unbent, and inside whatever
// glass it was already in
Bend passSheet(const vec3 direction, const bool insideGlass)
{
  Bend bend;
  bend.direction = direction;
  bend.insideGlass = insideGlass;

  return bend;
}

// Where that ray starts: past the sheet, both of whose faces it would hit
vec3 sheetRayOrigin(const vec3 position, const vec3 direction)
{
  return position + direction * glassRayOffset;
}

// Where the ray that goes on from a glass surface starts, with no minimum distance. A ray inside starts past the
// surface, which it would hit again. A ray outside starts before it, back along the incoming ray: it culls that surface's
// back face, and so still finds what touches the glass, such as the floor the glass stands on.
vec3 glassRayOrigin(const vec3 position, const vec3 incoming, const Bend bend)
{
  return bend.insideGlass ? position + bend.direction * glassRayOffset : position - incoming * glassRayOffset;
}

#endif
