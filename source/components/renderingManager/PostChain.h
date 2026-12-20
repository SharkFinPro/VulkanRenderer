#ifndef VKE_POSTCHAIN_H
#define VKE_POSTCHAIN_H

#include "PostProcess.h"
#include "components/pipelines/implementations/common/PipelineTypes.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace vke {

  // The passes a view can run over its scene color, after the scene pass, in the order they appear. Engine-independent:
  // checked by the postChain headless test.
  enum class PostPass : uint8_t { bloom, tonemap, velocityDebug };

  inline constexpr std::array allPostPasses { PostPass::bloom, PostPass::tonemap, PostPass::velocityDebug };

  inline constexpr std::size_t s_postPassCount = allPostPasses.size();

  // How a pass uses the HDR images: a transform reads the current one and writes the other, which then becomes the
  // current one; a side pass reads the current one and writes images of its own, leaving the current one as it is;
  // the final pass reads the current one and writes the display image.
  enum class PostPassKind : uint8_t { transform, side, final };

  // The images a pass reads and writes: the scene resolve image, the ping-pong HDR image, the 8-bit display image, and
  // none for a pass that writes images of its own
  enum class PostImage : uint8_t { scene, pingPong, display, none };

  struct PostStep {
    PostPass pass;
    PostImage source;
    PostImage destination;
  };

  [[nodiscard]] constexpr PostPassKind postPassKind(const PostPass pass)
  {
    switch (pass)
    {
      case PostPass::bloom: return PostPassKind::side;
      case PostPass::tonemap:
      case PostPass::velocityDebug: return PostPassKind::final;
    }

    return PostPassKind::final;
  }

  // Whether any pass can be a transform, and so whether a view ever needs the ping-pong image
  [[nodiscard]] constexpr bool anyPostPassIsTransform()
  {
    return std::any_of(allPostPasses.begin(), allPostPasses.end(),
                       [](const PostPass pass) { return postPassKind(pass) == PostPassKind::transform; });
  }

  inline constexpr bool s_postPassesNeedPingPong = anyPostPassIsTransform();

  // What decides a view's chain: whether its target holds the bloom's images, and whether it shows the velocity debug
  // view
  struct PostChainOptions {
    bool bloom = false;
    bool velocityDebug = false;
  };

  // The passes of a view, in order, written to out, and how many: the bloom when options.bloom is set, then the
  // tonemap; with options.velocityDebug the chain is the velocity visualization alone, which replaces the tonemap and
  // needs no bloom. out holds at least s_postPassCount; a pass that does not fit is dropped.
  [[nodiscard]] constexpr std::size_t buildPostChain(const PostChainOptions& options,
                                                     const std::span<PostPass> out)
  {
    std::size_t count = 0;

    const auto append = [&](const PostPass pass) {
      if (count < out.size())
      {
        out[count++] = pass;
      }
    };

    if (options.velocityDebug)
    {
      append(PostPass::velocityDebug);

      return count;
    }

    if (options.bloom)
    {
      append(PostPass::bloom);
    }

    append(PostPass::tonemap);

    return count;
  }

  // The chain of a view's settings: the velocity debug view alone, else the bloom when bloomActive and the tonemap
  [[nodiscard]] constexpr std::size_t buildPostChain(const PostProcessSettings& settings,
                                                     const std::span<PostPass> out)
  {
    const bool velocityDebug = settings.debugView == PostDebugView::velocity;

    const PostChainOptions options {
      .bloom = bloomActive(settings.bloom) && !velocityDebug,
      .velocityDebug = velocityDebug
    };

    return buildPostChain(options, out);
  }

  [[nodiscard]] constexpr bool postChainHas(const std::span<const PostPass> chain,
                                            const PostPass pass)
  {
    return std::find(chain.begin(), chain.end(), pass) != chain.end();
  }

  // Not empty, each pass at most once, and exactly one final pass (the tonemap or a debug view), last
  [[nodiscard]] constexpr bool isValidPostChain(const std::span<const PostPass> chain)
  {
    const auto once = [chain](const PostPass pass) {
      return std::count(chain.begin(), chain.end(), pass) <= 1;
    };

    const auto finals = std::count_if(chain.begin(), chain.end(),
                                      [](const PostPass pass) { return postPassKind(pass) == PostPassKind::final; });

    return !chain.empty() && postPassKind(chain.back()) == PostPassKind::final && finals == 1
      && std::all_of(allPostPasses.begin(), allPostPasses.end(), once);
  }

  // Passes of these kinds, in order. The image a pass reads is the scene image, then the other HDR image after each
  // transform, alternating.
  [[nodiscard]] constexpr PostImage postSource(const std::span<const PostPassKind> kinds,
                                               const std::size_t index)
  {
    const auto before = kinds.first(std::min(index, kinds.size()));
    const auto transforms = std::count(before.begin(), before.end(), PostPassKind::transform);

    return transforms % 2 == 0 ? PostImage::scene : PostImage::pingPong;
  }

  // A transform writes the HDR image it did not read, the final pass the display, a side pass no HDR image.
  [[nodiscard]] constexpr PostImage postDestination(const std::span<const PostPassKind> kinds,
                                                    const std::size_t index)
  {
    switch (index < kinds.size() ? kinds[index] : PostPassKind::final)
    {
      case PostPassKind::transform:
        return postSource(kinds, index) == PostImage::scene ? PostImage::pingPong : PostImage::scene;
      case PostPassKind::side:
        return PostImage::none;
      case PostPassKind::final:
        break;
    }

    return PostImage::display;
  }

  // Whether the chain has a transform pass, which needs the ping-pong image
  [[nodiscard]] constexpr bool postChainNeedsPingPong(const std::span<const PostPass> chain)
  {
    return std::any_of(chain.begin(), chain.end(),
                       [](const PostPass pass) { return postPassKind(pass) == PostPassKind::transform; });
  }

  [[nodiscard]] constexpr PostStep postStep(const std::span<const PostPass> chain,
                                            const std::size_t index)
  {
    std::array<PostPassKind, s_postPassCount> kinds {};
    const std::size_t count = std::min(chain.size(), kinds.size());

    for (std::size_t i = 0; i < count; ++i)
    {
      kinds[i] = postPassKind(chain[i]);
    }

    return {
      .pass = chain[index],
      .source = postSource(std::span<const PostPassKind>(kinds.data(), count), index),
      .destination = postDestination(std::span<const PostPassKind>(kinds.data(), count), index)
    };
  }

  // A string literal: the pass's GPU span name
  [[nodiscard]] constexpr const char* postPassName(const PostPass pass)
  {
    switch (pass)
    {
      case PostPass::bloom: return "Bloom";
      case PostPass::tonemap: return "Tonemap";
      case PostPass::velocityDebug: return "Velocity debug";
    }

    return "";
  }

  // The pipeline a pass draws with; the tonemap composites the bloom when the chain has one, and the bloom's first
  // pipeline is its prefilter (it draws with three, see recordBloom). The velocity debug pass reads the velocity
  // images, not the chain's image.
  [[nodiscard]] constexpr PipelineType postPassPipeline(const PostPass pass,
                                                        const bool bloomed = false)
  {
    switch (pass)
    {
      case PostPass::bloom: return PipelineType::bloomPrefilter;
      case PostPass::tonemap: return bloomed ? PipelineType::tonemapBloom : PipelineType::tonemap;
      case PostPass::velocityDebug: return PipelineType::velocityDebug;
    }

    return PipelineType::tonemap;
  }

  static_assert(isValidPostChain(std::array { PostPass::tonemap }));
  static_assert(isValidPostChain(std::array { PostPass::bloom, PostPass::tonemap }));
  static_assert(isValidPostChain(std::array { PostPass::velocityDebug }));

} // namespace vke

#endif //VKE_POSTCHAIN_H
