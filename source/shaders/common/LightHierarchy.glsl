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

// The next light of the tree that holds the position, its index in its type's light buffer, or -1 when there is none left
int nextTreeLight(LightNodes tree, VKE_INOUT(LightTreeWalk) walk, vec3 position)
{
  while (walk.node < walk.end)
  {
    const LightNode node = tree.nodes[walk.node];
    const bool held = lightNodeHolds(node, position);
    walk.node = held ? walk.node + 1u : node.next;

    if (held && node.light >= 0)
    {
      return node.light;
    }
  }

  return -1;
}

// The index of the k-th light of a type that has no range, which reaches every point
uint rangelessTreeLight(LightWords lists, uint pointNodes, uint spotNodes, uint pointRangeless, bool spot, uint k)
{
  return lists.words[(pointNodes + spotNodes) * lightNodeWords + (spot ? pointRangeless : 0u) + k];
}

// A walk over all the lights of one type that may reach a position: those without a range, then those of its tree
struct LightTypeWalk {
  bool spot;
  uint listed;    // The lights without a range given so far
  uint listedEnd;
  LightTreeWalk tree;
  uint place;     // Where the light given stands in an order all positions share, 0xFFFFFFFF past the last
};

LightTypeWalk startLightTypeWalk(uint pointNodes, uint spotNodes, uint pointRangeless, uint spotRangeless, bool spot)
{
  LightTypeWalk walk;
  walk.spot = spot;
  walk.listed = 0u;
  walk.listedEnd = spot ? spotRangeless : pointRangeless;
  walk.tree = startLightTree(pointNodes, spotNodes, spot);
  walk.place = 0u;

  return walk;
}

// The next light, its index in its type's light buffer, or -1 when there is none left. The buffer is read only for a
// count that is not 0.
int nextLightOfType(LightNodes tree, LightWords lists, uint pointNodes, uint spotNodes, uint pointRangeless,
                    VKE_INOUT(LightTypeWalk) walk, vec3 position)
{
  if (walk.listed < walk.listedEnd)
  {
    walk.place = walk.listed;

    return int(rangelessTreeLight(lists, pointNodes, spotNodes, pointRangeless, walk.spot, walk.listed++));
  }

  const int light = nextTreeLight(tree, walk.tree, position);
  walk.place = light < 0 ? 0xFFFFFFFFu : walk.listedEnd + walk.tree.node;

  return light;
}
