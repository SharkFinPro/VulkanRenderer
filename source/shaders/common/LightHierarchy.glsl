// The walk of the light hierarchy, which lighting/lights/LightHierarchy.h builds and describes: the lights that reach any
// world space point. An includer reads the buffer through the device address in the light metadata block
// (LightMetadataUniform), which is 0 when there is none, so it walks only trees whose node counts are not 0. It enables
// GL_EXT_buffer_reference, and GL_EXT_buffer_reference_uvec2 to make the two references from the address. The
// lightHierarchy test compiles this file as C++, with VKE_LIGHT_HIERARCHY_CPP defined and the two reference types
// declared by itself, so float literals carry an f.

struct LightNode {
  vec3 boundsMin; // A leaf's light position
  uint next;      // The first node past this subtree
  vec3 boundsMax; // A leaf's squared range in x
  int light;      // -1 for an interior node
};

const uint lightNodeWords = 8u;

// How much farther than its range, in squared distance, a leaf holds a point: the caller's own range test follows
const float lightLeafSlack = 1.0001f;

#ifndef VKE_LIGHT_HIERARCHY_CPP
layout(buffer_reference, std430) readonly buffer LightNodes {
  LightNode nodes[];
};

// The same buffer as words, which the lists of the lights without a range are read from
layout(buffer_reference, std430) readonly buffer LightWords {
  uint words[];
};

#define VKE_INOUT(type) inout type
#else
#define VKE_INOUT(type) type&
#endif

// One type's tree walk: the next node to visit and the end of the tree
struct LightTreeWalk {
  uint node;
  uint end;
};

// The point lights' tree comes first; a walk of an empty tree is over at once
LightTreeWalk startLightTree(uint pointNodes, uint spotNodes, bool spot)
{
  LightTreeWalk walk;
  walk.node = spot ? pointNodes : 0u;
  walk.end = spot ? pointNodes + spotNodes : pointNodes;

  return walk;
}

// Whether the walk goes into a node for this position
bool lightNodeHolds(LightNode node, vec3 position)
{
  if (node.light >= 0)
  {
    const vec3 toLight = node.boundsMin - position;

    return dot(toLight, toLight) < node.boundsMax.x * lightLeafSlack;
  }

  return all(greaterThanEqual(position, node.boundsMin)) && all(lessThanEqual(position, node.boundsMax));
}

// Takes the walk over node `at`, loaded as `node`, when the walk waits there, and returns its light when it is a leaf
// that holds the position, else -1. A walk that waits further on is left as it is, so a subgroup can walk together: it
// loads the least node any of its invocations waits at, until that is the end.
int visitLightNode(LightNode node, uint at, vec3 position, VKE_INOUT(LightTreeWalk) walk)
{
  if (walk.node != at)
  {
    return -1;
  }

  const bool held = lightNodeHolds(node, position);
  walk.node = held ? at + 1u : node.next;

  return held ? node.light : -1;
}

// The next light of the tree that holds the position, its index in its type's light buffer, or -1 when there is none left
int nextTreeLight(LightNodes tree, VKE_INOUT(LightTreeWalk) walk, vec3 position)
{
  while (walk.node < walk.end)
  {
    const int light = visitLightNode(tree.nodes[walk.node], walk.node, position, walk);

    if (light >= 0)
    {
      return light;
    }
  }

  return -1;
}

// The index of the k-th light of a type that has no range, which reaches every point
uint rangelessTreeLight(LightWords lists, uint pointNodes, uint spotNodes, uint pointRangeless, bool spot, uint k)
{
  return lists.words[(pointNodes + spotNodes) * lightNodeWords + (spot ? pointRangeless : 0u) + k];
}
