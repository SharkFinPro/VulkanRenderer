// Headless checks of the post chain plan: how a view's settings build its chain, which chains are valid, and which image
// each pass reads and writes for chains of any length and mix of kinds. No engine, no GPU: ctest runs this.
#include "source/components/renderingManager/PostChain.h"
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
  }

  void checkBuiltChainsAreValid()
  {
    vke::PostProcessSettings settings;

    const auto plain = chainOf(settings);
    check(vke::isValidPostChain(plain), "the default settings build a valid chain");

    settings.bloom.enabled = true;
    const auto bloomed = chainOf(settings);
    check(vke::isValidPostChain(bloomed), "the settings with bloom build a valid chain");

    settings.debugView = vke::PostDebugView::velocity;
    const auto debug = chainOf(settings);
    check(vke::isValidPostChain(debug), "the settings with the velocity debug view build a valid chain");
  }

  void checkKinds()
  {
    check(vke::postPassKind(PostPass::bloom) == PostPassKind::side, "bloom is a side pass");
    check(vke::postPassKind(PostPass::tonemap) == PostPassKind::final, "the tonemap is the final pass");
    check(vke::postPassKind(PostPass::velocityDebug) == PostPassKind::final, "the velocity debug view is a final pass");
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

      if (kinds[i] == PostPassKind::transform)
      {
        current = destination;
      }
    }
  }

  // Properties over every chain of up to six passes of the three kinds that ends in the final pass
  void checkProperties()
  {
    ChainProperties totals;

    for (std::size_t length = 1; length <= 6; ++length)
    {
      const std::size_t combinations = std::size_t { 1 } << (length - 1);

      for (std::size_t bits = 0; bits < combinations; ++bits)
      {
        Kinds kinds;

        for (std::size_t i = 0; i + 1 < length; ++i)
        {
          kinds.push_back((bits >> i) & 1 ? PostPassKind::side : PostPassKind::transform);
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
    check(std::string_view(vke::postPassName(PostPass::bloom)) == "Bloom", "bloom's span name");
    check(std::string_view(vke::postPassName(PostPass::tonemap)) == "Tonemap", "tonemap's span name");
    check(vke::postPassPipeline(PostPass::tonemap) == vke::PipelineType::tonemap, "tonemap's pipeline");
    check(vke::postPassPipeline(PostPass::tonemap, true) == vke::PipelineType::tonemapBloom,
          "the tonemap with a bloom composites it");
    check(vke::postPassPipeline(PostPass::bloom) == vke::PipelineType::bloomPrefilter, "bloom starts with its prefilter");
    check(std::string_view(vke::postPassName(PostPass::velocityDebug)) == "Velocity debug", "the debug view's span name");
    check(vke::postPassPipeline(PostPass::velocityDebug, true) == vke::PipelineType::velocityDebug,
          "the debug view's pipeline");
  }

} // namespace

int main()
{
  checkBuild();
  checkValidity();
  checkBuiltChainsAreValid();
  checkKinds();
  checkPlannedChains();
  checkTransformSequences();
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
