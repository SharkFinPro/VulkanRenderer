// Which neighbor's surface a pixel the G-buffer does not mark is lit as (lighting/DeferredLighting.frag). Such a pixel
// with geometry has its center covered by something drawn forward (a curtain, foliage), which need not cover all its
// samples; the others show what lies behind, which the G-buffer holds only at the neighbors. Written in the subset GLSL
// and GLM share, so the deferred check compiles this file as C++.
#ifndef VKE_DEFERRED_NEIGHBOR_GLSL
#define VKE_DEFERRED_NEIGHBOR_GLSL

// The neighbors in the order they are considered: the four that share an edge, then the diagonal ones
const int deferredNeighborCount = 8;
const int deferredEdgeNeighborCount = 4;

ivec2 deferredNeighborOffset(int i)
{
  if (i < deferredEdgeNeighborCount)
  {
    return ivec2(i < 2 ? 2 * i - 1 : 0, i < 2 ? 0 : 2 * i - 5);
  }

  return ivec2(i % 2 == 0 ? -1 : 1, i < 6 ? -1 : 1);
}

// The neighbor to light a pixel of depth ownDepth as, or -1 for none. depths holds the neighbors' depth values in the
// order above, 0 for one the G-buffer does not mark. Only one farther than the pixel counts. An edge neighbor goes
// before a diagonal one, the nearest surface first among either, and the earlier of equals.
int deferredNeighbor(float ownDepth, float depths[deferredNeighborCount])
{
  int best = -1;

  for (int i = 0; i < deferredNeighborCount; ++i)
  {
    if (i == deferredEdgeNeighborCount && best >= 0)
    {
      break;
    }

    if (depths[i] > ownDepth && (best < 0 || depths[i] < depths[best]))
    {
      best = i;
    }
  }

  return best;
}

#endif
