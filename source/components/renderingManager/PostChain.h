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
  enum class PostPass : uint8_t { temporal, bloom, tonemap, velocityDebug, lightTileDebug, gbufferDebug };

  inline constexpr std::array allPostPasses { PostPass::temporal, PostPass::bloom, PostPass::tonemap,
                                              PostPass::velocityDebug, PostPass::lightTileDebug,
                                              PostPass::gbufferDebug };

  inline constexpr std::size_t s_postPassCount = allPostPasses.size();

  // How a pass uses the HDR images: a transform reads the current one and writes the other, which then becomes the
  // current one; a temporal pass reads the current one and writes the view's history image, which then becomes the
  // current one, so it needs no copy out of the history; a side pass reads the current one and writes images of its
  // own, leaving the current one as it is; the final pass reads the current one and writes the display image.
  enum class PostPassKind : uint8_t { transform, temporal, side, final };

  // The images a pass reads and writes: the scene resolve image, the ping-pong HDR image, the history image the
  // temporal pass wrote this frame, the 8-bit display image, and none for a pass that writes images of its own
  enum class PostImage : uint8_t { scene, pingPong, temporal, display, none };

  struct PostStep {
    PostPass pass;
    PostImage source;
    PostImage destination;
  };

  [[nodiscard]] constexpr PostPassKind postPassKind(const PostPass pass)
  {
    switch (pass)
    {
      case PostPass::temporal: return PostPassKind::temporal;
      case PostPass::bloom: return PostPassKind::side;
      case PostPass::tonemap:
      case PostPass::velocityDebug:
      case PostPass::lightTileDebug:
      case PostPass::gbufferDebug: return PostPassKind::final;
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

  // What decides a view's chain: whether its target holds the temporal history and the bloom's images, and whether it
  // shows a debug view (velocity, or one of the light tile or G-buffer ones)
  struct PostChainOptions {
    bool temporal = false;
    bool bloom = false;
    bool velocityDebug = false;
    bool lightTileDebug = false;
    bool gbufferDebug = false;
  };

  // The pass of the debug view the options ask for, if any; velocity before light tiles before the G-buffer
  [[nodiscard]] constexpr bool postDebugPass(const PostChainOptions& options,
                                             PostPass& pass)
  {
    pass = options.velocityDebug    ? PostPass::velocityDebug
           : options.lightTileDebug ? PostPass::lightTileDebug
                                    : PostPass::gbufferDebug;

    return options.velocityDebug || options.lightTileDebug || options.gbufferDebug;
  }

  // The passes of a view, in order, written to out, and how many: the temporal resolve when options.temporal is set,
  // the bloom when options.bloom is set, then the tonemap; with a debug view's option set the chain is that
  // visualization alone, which replaces the tonemap and needs no temporal resolve or bloom. out holds at least
  // s_postPassCount; a pass that does not fit is dropped.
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

    if (PostPass debugPass {}; postDebugPass(options, debugPass))
    {
      append(debugPass);

      return count;
    }

    if (options.temporal)
    {
      append(PostPass::temporal);
    }

    if (options.bloom)
    {
      append(PostPass::bloom);
    }

    append(PostPass::tonemap);

    return count;
  }

  // The chain of a view's settings: its debug view alone, else the temporal resolve when taaActive, the bloom
  // when bloomActive and the tonemap
  [[nodiscard]] constexpr std::size_t buildPostChain(const PostProcessSettings& settings,
                                                     const std::span<PostPass> out)
  {
    const bool debug = settings.debugView != PostDebugView::none;

    const PostChainOptions options {
      .temporal = taaActive(settings.taa) && !debug,
      .bloom = bloomActive(settings.bloom) && !debug,
      .velocityDebug = settings.debugView == PostDebugView::velocity,
      .lightTileDebug = showsLightTiles(settings.debugView),
      .gbufferDebug = showsGBuffer(settings.debugView)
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

  // The HDR image a transform writes when it reads the current one: the other of the scene and ping-pong images, and
  // the scene image after the history (which a transform must leave alone)
  [[nodiscard]] constexpr PostImage postOtherImage(const PostImage current)
  {
    return current == PostImage::scene ? PostImage::pingPong : PostImage::scene;
  }

  // Passes of these kinds, in order. The image a pass reads is the scene image, then the image the last transform or
  // temporal pass before it wrote.
  [[nodiscard]] constexpr PostImage postSource(const std::span<const PostPassKind> kinds,
                                               const std::size_t index)
  {
    PostImage current = PostImage::scene;

    for (std::size_t i = 0; i < std::min(index, kinds.size()); ++i)
    {
      if (kinds[i] == PostPassKind::transform)
      {
        current = postOtherImage(current);
      }
      else if (kinds[i] == PostPassKind::temporal)
      {
        current = PostImage::temporal;
      }
    }

    return current;
  }

  // A transform writes the HDR image it did not read, the temporal pass the history, the final pass the display, a side
  // pass no HDR image.
  [[nodiscard]] constexpr PostImage postDestination(const std::span<const PostPassKind> kinds,
                                                    const std::size_t index)
  {
    switch (index < kinds.size() ? kinds[index] : PostPassKind::final)
    {
      case PostPassKind::transform:
        return postOtherImage(postSource(kinds, index));
      case PostPassKind::temporal:
        return PostImage::temporal;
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
      case PostPass::temporal: return "Temporal";
      case PostPass::bloom: return "Bloom";
      case PostPass::tonemap: return "Tonemap";
      case PostPass::velocityDebug: return "Velocity debug";
      case PostPass::lightTileDebug: return "Light tile debug";
      case PostPass::gbufferDebug: return "G-buffer debug";
    }

    return "";
  }

  // The pipeline a pass draws with; the tonemap composites the bloom when the chain has one, and the bloom's first
  // pipeline is its prefilter (it draws with three, see recordBloom). The temporal resolve and the debug passes read
  // the velocity images besides the chain's image.
  [[nodiscard]] constexpr PipelineType postPassPipeline(const PostPass pass,
                                                        const bool bloomed = false)
  {
    switch (pass)
    {
      case PostPass::temporal: return PipelineType::temporalResolve;
      case PostPass::bloom: return PipelineType::bloomPrefilter;
      case PostPass::tonemap: return bloomed ? PipelineType::tonemapBloom : PipelineType::tonemap;
      case PostPass::velocityDebug: return PipelineType::velocityDebug;
      case PostPass::lightTileDebug: return PipelineType::lightTileDebug;
      case PostPass::gbufferDebug: return PipelineType::gbufferDebug;
    }

    return PipelineType::tonemap;
  }

  static_assert(isValidPostChain(std::array { PostPass::tonemap }));
  static_assert(isValidPostChain(std::array { PostPass::bloom, PostPass::tonemap }));
  static_assert(isValidPostChain(std::array { PostPass::temporal, PostPass::bloom, PostPass::tonemap }));
  static_assert(isValidPostChain(std::array { PostPass::velocityDebug }));
  static_assert(isValidPostChain(std::array { PostPass::lightTileDebug }));
  static_assert(isValidPostChain(std::array { PostPass::gbufferDebug }));

} // namespace vke

#endif //VKE_POSTCHAIN_H
