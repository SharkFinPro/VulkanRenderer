// Headless checks of the post chain plan: how a view's settings build its chain, which chains are valid, and which image
// each pass reads and writes for chains of any length and mix of kinds. No engine, no GPU: ctest runs this.
#include "source/components/renderingManager/PostChain.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

  using vke::PostImage;
  using vke::PostPass;
  using vke::PostPassKind;

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const std::string& name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  std::vector<PostPass> chainOf(const vke::PostProcessSettings& settings)
  {
    std::array<PostPass, vke::s_postPassCount> passes {};
    const std::size_t count = vke::buildPostChain(settings, passes);

    return { passes.begin(), passes.begin() + static_cast<std::ptrdiff_t>(count) };
  }

  void checkBuild()
  {
    vke::PostProcessSettings settings;

    check(chainOf(settings) == std::vector { PostPass::tonemap }, "without bloom the chain is the tonemap");

    settings.bloom.enabled = true;
    check(chainOf(settings) == std::vector { PostPass::bloom, PostPass::tonemap }, "bloom comes before the tonemap");

    std::array<PostPass, 1> small {};
    check(vke::buildPostChain(settings, small) == 1, "a chain that does not fit is cut to the capacity");

    settings.debugView = vke::PostDebugView::velocity;
    check(chainOf(settings) == std::vector { PostPass::velocityDebug },
          "the velocity debug view replaces the tonemap and the bloom");

    std::array<PostPass, vke::s_postPassCount> passes {};
    check(vke::buildPostChain(vke::PostChainOptions { .bloom = true, .velocityDebug = true }, passes) == 1
          && passes[0] == PostPass::velocityDebug,
          "the debug view stands alone however the bloom is held");
    check(vke::buildPostChain(vke::PostChainOptions { .bloom = true }, passes) == 2,
          "a held bloom without the debug view is the bloom and tonemap");

    settings = {};
    settings.taa.enabled = true;
    check(chainOf(settings) == std::vector { PostPass::temporal, PostPass::tonemap },
          "temporal anti-aliasing resolves before the tonemap");

    settings.bloom.enabled = true;
    check(chainOf(settings) == std::vector { PostPass::temporal, PostPass::bloom, PostPass::tonemap },
          "the bloom reads the resolved image: temporal, bloom, tonemap");

    settings.debugView = vke::PostDebugView::velocity;
    check(chainOf(settings) == std::vector { PostPass::velocityDebug },
          "the debug view replaces the temporal resolve too");

    check(vke::buildPostChain(vke::PostChainOptions { .temporal = true, .velocityDebug = true }, passes) == 1,
          "the debug view stands alone however the history is held");
    check(vke::buildPostChain(vke::PostChainOptions { .temporal = true }, passes) == 2,
          "a held history without the debug view is the resolve and tonemap");

    for (const vke::PostDebugView view : { vke::PostDebugView::lightTiles, vke::PostDebugView::lightTilesWalked })
    {
      settings.debugView = view;
      check(chainOf(settings) == std::vector { PostPass::lightTileDebug },
            "a light tile debug view is the only pass too");
    }

    settings = {};
    settings.taa.enabled = false;
    settings.taa.currentWeight = 0.3f;
    check(chainOf(settings) == std::vector { PostPass::tonemap }, "a disabled TAA adds no pass");
  }

  void checkGBufferViews()
  {
    vke::PostProcessSettings settings;
    settings.bloom.enabled = true;
    settings.taa.enabled = true;

    for (const vke::PostDebugView view : { vke::PostDebugView::gbufferColor, vke::PostDebugView::gbufferSpecular,
                                           vke::PostDebugView::gbufferNormal, vke::PostDebugView::gbufferDepth })
    {
      settings.debugView = view;
      check(chainOf(settings) == std::vector { PostPass::gbufferDebug },
            "a G-buffer debug view is the only pass too");
    }

    check(vke::isValidPostChain(std::array { PostPass::gbufferDebug }), "the G-buffer debug view alone is valid");
  }

  void checkValidity()
  {
    constexpr std::array<PostPass, 0> empty {};
    constexpr std::array twice { PostPass::tonemap, PostPass::tonemap };
    constexpr std::array bloomLast { PostPass::tonemap, PostPass::bloom };
    constexpr std::array bloomTwice { PostPass::bloom, PostPass::bloom, PostPass::tonemap };
    constexpr std::array bloomOnly { PostPass::bloom };

    check(vke::isValidPostChain(std::array { PostPass::tonemap }), "the tonemap alone is valid");
    check(vke::isValidPostChain(std::array { PostPass::bloom, PostPass::tonemap }), "bloom then tonemap is valid");
    check(!vke::isValidPostChain(empty), "an empty chain is invalid");
    check(!vke::isValidPostChain(twice), "tonemap twice is invalid");
    check(!vke::isValidPostChain(bloomLast), "the tonemap must be last");
    check(!vke::isValidPostChain(bloomTwice), "a pass at most once");
    check(!vke::isValidPostChain(bloomOnly), "a chain without the tonemap is invalid");
    check(vke::isValidPostChain(std::array { PostPass::velocityDebug }), "the velocity debug view alone is valid");
    check(!vke::isValidPostChain(std::array { PostPass::tonemap, PostPass::velocityDebug }),
          "two final passes are invalid");
    check(!vke::isValidPostChain(std::array { PostPass::velocityDebug, PostPass::tonemap }),
          "two final passes are invalid in either order");
    check(vke::isValidPostChain(std::array { PostPass::temporal, PostPass::tonemap }),
          "temporal then tonemap is valid");
    check(!vke::isValidPostChain(std::array { PostPass::temporal, PostPass::temporal, PostPass::tonemap }),
          "the temporal pass at most once");
    check(!vke::isValidPostChain(std::array { PostPass::tonemap, PostPass::temporal }),
          "the temporal pass must come before the final pass");
  }

  void checkBuiltChainsAreValid()
  {
    vke::PostProcessSettings settings;

    const auto plain = chainOf(settings);
    check(vke::isValidPostChain(plain), "the default settings build a valid chain");

    settings.bloom.enabled = true;
    const auto bloomed = chainOf(settings);
    check(vke::isValidPostChain(bloomed), "the settings with bloom build a valid chain");

    settings.taa.enabled = true;
    const auto resolved = chainOf(settings);
    check(vke::isValidPostChain(resolved), "the settings with TAA and bloom build a valid chain");

    settings.debugView = vke::PostDebugView::velocity;
    const auto debug = chainOf(settings);
    check(vke::isValidPostChain(debug), "the settings with the velocity debug view build a valid chain");
  }

  void checkKinds()
  {
    check(vke::postPassKind(PostPass::bloom) == PostPassKind::side, "bloom is a side pass");
    check(vke::postPassKind(PostPass::tonemap) == PostPassKind::final, "the tonemap is the final pass");
    check(vke::postPassKind(PostPass::velocityDebug) == PostPassKind::final, "the velocity debug view is a final pass");
    check(vke::postPassKind(PostPass::temporal) == PostPassKind::temporal, "the resolve is a temporal pass");
    check(!vke::s_postPassesNeedPingPong, "no pass is a transform, so no view needs the ping-pong image");
  }

  void checkPlannedChains()
  {
    const std::array bloomed { PostPass::bloom, PostPass::tonemap };
    const vke::PostStep bloom = vke::postStep(bloomed, 0);
    const vke::PostStep tonemap = vke::postStep(bloomed, 1);

    check(bloom.source == PostImage::scene && bloom.destination == PostImage::none,
          "bloom reads the scene and writes images of its own");
    check(tonemap.source == PostImage::scene && tonemap.destination == PostImage::display,
          "the tonemap after bloom still reads the scene");

    const std::array alone { PostPass::tonemap };
    const vke::PostStep single = vke::postStep(alone, 0);

    check(single.source == PostImage::scene && single.destination == PostImage::display,
          "a one-pass chain reads the scene and writes the display");
    check(vke::postChainHas(bloomed, PostPass::bloom) && !vke::postChainHas(alone, PostPass::bloom),
          "postChainHas finds the bloom");
    check(!vke::postChainNeedsPingPong(bloomed), "a chain of side and final passes needs no ping-pong image");

    const std::array resolved { PostPass::temporal, PostPass::bloom, PostPass::tonemap };
    const vke::PostStep resolve = vke::postStep(resolved, 0);
    const vke::PostStep resolvedBloom = vke::postStep(resolved, 1);
    const vke::PostStep resolvedTonemap = vke::postStep(resolved, 2);

    check(resolve.source == PostImage::scene && resolve.destination == PostImage::temporal,
          "the resolve reads the scene and writes the history image");
    check(resolvedBloom.source == PostImage::temporal && resolvedBloom.destination == PostImage::none,
          "the bloom after the resolve reads the history image");
    check(resolvedTonemap.source == PostImage::temporal && resolvedTonemap.destination == PostImage::display,
          "the tonemap after the resolve reads the history image");
    check(!vke::postChainNeedsPingPong(resolved), "the resolve needs no ping-pong image: it writes the history");

    const std::array debug { PostPass::velocityDebug };
    const vke::PostStep debugStep = vke::postStep(debug, 0);

    check(debugStep.pass == PostPass::velocityDebug && debugStep.destination == PostImage::display,
          "the velocity debug view writes the display");
  }

  using Kinds = std::vector<PostPassKind>;

  // The expected current image before each pass, counting transforms alone
  struct Expected {
    PostImage source;
    PostImage destination;
  };

  void checkPlan(const Kinds& kinds,
                 const std::vector<Expected>& expected,
                 const std::string& name)
  {
    bool matches = kinds.size() == expected.size();

    for (std::size_t i = 0; matches && i < kinds.size(); ++i)
    {
      matches = vke::postSource(kinds, i) == expected[i].source
        && vke::postDestination(kinds, i) == expected[i].destination;
    }

    check(matches, name);
  }

  void checkTransformSequences()
  {
    constexpr PostPassKind t = PostPassKind::transform;
    constexpr PostPassKind s = PostPassKind::side;
    constexpr PostPassKind f = PostPassKind::final;

    checkPlan({ f }, { { PostImage::scene, PostImage::display } }, "final alone");

    checkPlan({ t, f }, { { PostImage::scene, PostImage::pingPong }, { PostImage::pingPong, PostImage::display } },
              "a transform then the final");

    checkPlan({ t, t, f },
              { { PostImage::scene, PostImage::pingPong }, { PostImage::pingPong, PostImage::scene },
                { PostImage::scene, PostImage::display } },
              "two transforms alternate and the final reads the last one's image");

    checkPlan({ s, t, f },
              { { PostImage::scene, PostImage::none }, { PostImage::scene, PostImage::pingPong },
                { PostImage::pingPong, PostImage::display } },
              "a side pass before a transform reads the scene");

    checkPlan({ t, s, f },
              { { PostImage::scene, PostImage::pingPong }, { PostImage::pingPong, PostImage::none },
                { PostImage::pingPong, PostImage::display } },
              "a side pass after a transform reads its result and leaves the current image");

    checkPlan({ t, s, t, s, f },
              { { PostImage::scene, PostImage::pingPong }, { PostImage::pingPong, PostImage::none },
                { PostImage::pingPong, PostImage::scene }, { PostImage::scene, PostImage::none },
                { PostImage::scene, PostImage::display } },
              "side passes between transforms keep the alternation");
  }

  void checkTemporalSequences()
  {
    constexpr PostPassKind t = PostPassKind::transform;
    constexpr PostPassKind s = PostPassKind::side;
    constexpr PostPassKind f = PostPassKind::final;
    constexpr PostPassKind h = PostPassKind::temporal;

    checkPlan({ h, f }, { { PostImage::scene, PostImage::temporal }, { PostImage::temporal, PostImage::display } },
              "a temporal pass then the final reads the history");

    checkPlan({ s, h, s, f },
              { { PostImage::scene, PostImage::none }, { PostImage::scene, PostImage::temporal },
                { PostImage::temporal, PostImage::none }, { PostImage::temporal, PostImage::display } },
              "a side pass before the temporal pass reads the scene, one after it the history");

    checkPlan({ t, h, f },
              { { PostImage::scene, PostImage::pingPong }, { PostImage::pingPong, PostImage::temporal },
                { PostImage::temporal, PostImage::display } },
              "a temporal pass after a transform reads its image");

    checkPlan({ h, t, f },
              { { PostImage::scene, PostImage::temporal }, { PostImage::temporal, PostImage::scene },
                { PostImage::scene, PostImage::display } },
              "a transform after the temporal pass writes the scene image, never the history");
  }

  struct ChainProperties {
    bool chained = true;
    bool noSelfCopy = true;
    bool sidesKeep = true;
    bool displayOnlyLast = true;
  };

  // Folds the properties of one chain into the totals
  void examineChain(const Kinds& kinds,
                    ChainProperties& totals)
  {
    PostImage current = PostImage::scene;

    for (std::size_t i = 0; i < kinds.size(); ++i)
    {
      const PostImage source = vke::postSource(kinds, i);
      const PostImage destination = vke::postDestination(kinds, i);

      totals.chained = totals.chained && source == current;
      totals.noSelfCopy = totals.noSelfCopy && source != destination;
      totals.sidesKeep = totals.sidesKeep && (kinds[i] != PostPassKind::side || destination == PostImage::none);
      totals.displayOnlyLast = totals.displayOnlyLast && (destination == PostImage::display) == (i + 1 == kinds.size());

      if (kinds[i] == PostPassKind::transform || kinds[i] == PostPassKind::temporal)
      {
        current = destination;
      }
    }
  }

  // Properties over every chain of up to six passes of the four kinds that ends in the final pass and has at most one
  // temporal pass, which a valid chain has
  void checkProperties()
  {
    constexpr std::array nonFinal { PostPassKind::transform, PostPassKind::side, PostPassKind::temporal };

    ChainProperties totals;

    for (std::size_t length = 1; length <= 6; ++length)
    {
      std::size_t combinations = 1;

      for (std::size_t i = 0; i + 1 < length; ++i)
      {
        combinations *= nonFinal.size();
      }

      for (std::size_t code = 0; code < combinations; ++code)
      {
        Kinds kinds;
        std::size_t rest = code;

        for (std::size_t i = 0; i + 1 < length; ++i)
        {
          kinds.push_back(nonFinal[rest % nonFinal.size()]);
          rest /= nonFinal.size();
        }

        if (std::count(kinds.begin(), kinds.end(), PostPassKind::temporal) > 1)
        {
          continue;
        }

        kinds.push_back(PostPassKind::final);
        examineChain(kinds, totals);
      }
    }

    check(totals.chained, "each pass reads the image the last transform wrote, or the scene");
    check(totals.noSelfCopy, "no pass reads and writes the same image");
    check(totals.sidesKeep, "a side pass writes no HDR image");
    check(totals.displayOnlyLast, "only the final pass writes the display");
  }

  void checkNames()
  {
    check(std::string_view(vke::postPassName(PostPass::temporal)) == "Temporal", "the resolve's span name");
    check(vke::postPassPipeline(PostPass::temporal) == vke::PipelineType::temporalResolve, "the resolve's pipeline");
    check(std::string_view(vke::postPassName(PostPass::bloom)) == "Bloom", "bloom's span name");
    check(std::string_view(vke::postPassName(PostPass::tonemap)) == "Tonemap", "tonemap's span name");
    check(vke::postPassPipeline(PostPass::tonemap) == vke::PipelineType::tonemap, "tonemap's pipeline");
    check(vke::postPassPipeline(PostPass::tonemap, true) == vke::PipelineType::tonemapBloom,
          "the tonemap with a bloom composites it");
    check(vke::postPassPipeline(PostPass::bloom) == vke::PipelineType::bloomPrefilter, "bloom starts with its prefilter");
    check(std::string_view(vke::postPassName(PostPass::velocityDebug)) == "Velocity debug", "the debug view's span name");
    check(vke::postPassPipeline(PostPass::velocityDebug, true) == vke::PipelineType::velocityDebug,
          "the debug view's pipeline");
    check(vke::isValidPostChain(std::array { PostPass::lightTileDebug }), "the light tile debug view alone is valid");
    check(std::string_view(vke::postPassName(PostPass::lightTileDebug)) == "Light tile debug" &&
          vke::postPassPipeline(PostPass::lightTileDebug) == vke::PipelineType::lightTileDebug,
          "the light tile debug view's span name and pipeline");
  }

} // namespace

int main()
{
  checkBuild();
  checkGBufferViews();
  checkValidity();
  checkBuiltChainsAreValid();
  checkKinds();
  checkPlannedChains();
  checkTransformSequences();
  checkTemporalSequences();
  checkProperties();
  checkNames();

  if (g_failures == 0)
  {
    std::cout << "postChain: " << g_checks << " checks passed\n";
    return 0;
  }

  std::cout << "postChain: " << g_failures << " of " << g_checks << " checks failed\n";
  return 1;
}
