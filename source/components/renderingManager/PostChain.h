#ifndef VKE_POSTCHAIN_H
#define VKE_POSTCHAIN_H

#include "components/pipelines/implementations/common/PipelineTypes.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace vke {

  // The passes a view runs over its scene color, after the scene pass. Engine-independent: checked by the postChain
  // headless test.
  enum class PostPass : uint8_t { tonemap };

  // The images a pass reads and writes: the scene resolve image, the ping-pong HDR image and the 8-bit display image
  enum class PostImage : uint8_t { scene, pingPong, display };

  struct PostStep {
    PostPass pass;
    PostImage source;
    PostImage destination;
  };

  // The chain every view runs, in order. The last pass maps the HDR image to the display image; a new HDR pass goes
  // before it.
  inline constexpr std::array postChain { PostPass::tonemap };

  // Not empty, and tonemap exactly once, last
  [[nodiscard]] constexpr bool isValidPostChain(const std::span<const PostPass> chain)
  {
    return !chain.empty() && chain.back() == PostPass::tonemap
      && std::count(chain.begin(), chain.end(), PostPass::tonemap) == 1;
  }

  // Passes that run before the last read one HDR image and write another
  [[nodiscard]] constexpr bool postChainNeedsPingPong(const std::span<const PostPass> chain)
  {
    return chain.size() > 1;
  }

  // Pass 0 reads the scene image; each later pass reads what the one before wrote.
  [[nodiscard]] constexpr PostImage postSource(const std::size_t index,
                                               const std::size_t count)
  {
    if (index == 0 || index >= count)
    {
      return PostImage::scene;
    }

    return index % 2 == 1 ? PostImage::pingPong : PostImage::scene;
  }

  // The HDR passes write the image they did not read (ping-pong, scene, ping-pong, ...); the last writes the display.
  [[nodiscard]] constexpr PostImage postDestination(const std::size_t index,
                                                    const std::size_t count)
  {
    if (index + 1 >= count)
    {
      return PostImage::display;
    }

    return index % 2 == 0 ? PostImage::pingPong : PostImage::scene;
  }

  [[nodiscard]] constexpr PostStep postStep(const std::span<const PostPass> chain,
                                            const std::size_t index)
  {
    return {
      .pass = chain[index],
      .source = postSource(index, chain.size()),
      .destination = postDestination(index, chain.size())
    };
  }

  // A string literal: the pass's GPU span name
  [[nodiscard]] constexpr const char* postPassName(const PostPass pass)
  {
    switch (pass)
    {
      case PostPass::tonemap: return "Tonemap";
    }

    return "";
  }

  [[nodiscard]] constexpr PipelineType postPassPipeline(const PostPass pass)
  {
    switch (pass)
    {
      case PostPass::tonemap: return PipelineType::tonemap;
    }

    return PipelineType::tonemap;
  }

  static_assert(isValidPostChain(postChain));

} // namespace vke

#endif //VKE_POSTCHAIN_H
