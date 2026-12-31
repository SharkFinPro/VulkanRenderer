#ifndef VKE_RELEASECHECK_H
#define VKE_RELEASECHECK_H

namespace vke {
  class VulkanEngine;
}

// Releases a render object that a batch of the coming frame names, and one that none names, then has the asset manager
// give memory back as it does when that runs out between frames. Returns whether only the first was kept, and that one
// no longer than its frame.
[[nodiscard]] bool checkRelease(vke::VulkanEngine& renderer);

#endif //VKE_RELEASECHECK_H
