#ifndef VKE_GBUFFER_H
#define VKE_GBUFFER_H

#include <cstdint>

namespace vke {

  // The push block of post/GBufferDebug.frag
  struct GBufferDebugPush {
    uint32_t channel = 0; // PostDebugView minus PostDebugView::gbufferColor
    float depthScale = 0.0f; // The projection's [2][2] and [3][2], which turn a depth value into a view depth
    float depthOffset = 0.0f;
    float farPlane = 1000.0f;
  };

} // namespace vke

#endif //VKE_GBUFFER_H
