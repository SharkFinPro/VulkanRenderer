// Headless checks of the post chain plan: which chains are valid, and which image each pass reads and writes for chains
// of any length. No engine, no GPU: ctest runs this.
#include "source/components/renderingManager/PostChain.h"
#include <array>
#include <cstddef>
#include <iostream>
#include <span>
#include <string>
#include <string_view>

namespace {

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

  void checkValidity()
  {
    constexpr std::array<vke::PostPass, 0> empty{};
    constexpr std::array twice { vke::PostPass::tonemap, vke::PostPass::tonemap };

    check(vke::isValidPostChain(vke::postChain), "the default chain is valid");
    check(!vke::isValidPostChain(empty), "an empty chain is invalid");
    check(!vke::isValidPostChain(twice), "tonemap twice is invalid");
  }

  void checkSinglePass()
  {
    const vke::PostStep step = vke::postStep(vke::postChain, 0);

    check(step.pass == vke::PostPass::tonemap, "step 0 is the tonemap");
    check(step.source == vke::PostImage::scene, "a one-pass chain reads the scene");
    check(step.destination == vke::PostImage::display, "a one-pass chain writes the display");
  }

  struct Plan {
    bool startsAtScene = true;
    bool endsAtDisplay = true;
    bool chained = true;
    bool noSelfCopy = true;
    bool displayOnlyLast = true;
  };

  Plan planOf(const std::size_t count)
  {
    Plan plan;
    plan.startsAtScene = vke::postSource(0, count) == vke::PostImage::scene;
    plan.endsAtDisplay = vke::postDestination(count - 1, count) == vke::PostImage::display;

    for (std::size_t i = 0; i < count; ++i)
    {
      const auto source = vke::postSource(i, count);
      const auto destination = vke::postDestination(i, count);

      plan.noSelfCopy = plan.noSelfCopy && source != destination;
      plan.displayOnlyLast = plan.displayOnlyLast && (destination == vke::PostImage::display) == (i + 1 == count);
      plan.displayOnlyLast = plan.displayOnlyLast && source != vke::PostImage::display;

      if (i > 0)
      {
        plan.chained = plan.chained && source == vke::postDestination(i - 1, count);
      }
    }

    return plan;
  }

  void checkPlans()
  {
    for (std::size_t count = 1; count <= 5; ++count)
    {
      const std::string label = " for " + std::to_string(count) + " passes";
      const Plan plan = planOf(count);

      check(plan.startsAtScene, "pass 0 reads the scene" + label);
      check(plan.endsAtDisplay, "the last pass writes the display" + label);
      check(plan.chained, "each pass reads what the previous one wrote" + label);
      check(plan.noSelfCopy, "no pass reads and writes the same image" + label);
      check(plan.displayOnlyLast, "only the last pass touches the display" + label);
    }
  }

  void checkPingPongNeed()
  {
    constexpr std::array<vke::PostPass, 5> passes { vke::PostPass::tonemap, vke::PostPass::tonemap,
                                                    vke::PostPass::tonemap, vke::PostPass::tonemap,
                                                    vke::PostPass::tonemap };

    for (std::size_t count = 1; count <= passes.size(); ++count)
    {
      const std::span<const vke::PostPass> chain(passes.data(), count);

      check(vke::postChainNeedsPingPong(chain) == (count > 1), "ping-pong is needed iff more than one pass: "
                                                                 + std::to_string(count));
    }

    check(vke::postChainNeedsPingPong(vke::postChain) == (vke::postChain.size() > 1),
          "the default chain needs ping-pong iff it has more than one pass");
  }

  void checkPingPongOrder()
  {
    check(vke::postDestination(0, 3) == vke::PostImage::pingPong, "the first HDR pass writes the ping-pong image");
    check(vke::postDestination(1, 3) == vke::PostImage::scene, "the second HDR pass writes the scene image again");
    check(vke::postSource(2, 3) == vke::PostImage::scene, "the last of three passes reads the scene image");
  }

  void checkNames()
  {
    check(std::string_view(vke::postPassName(vke::PostPass::tonemap)) == "Tonemap", "tonemap's span name");
    check(vke::postPassPipeline(vke::PostPass::tonemap) == vke::PipelineType::tonemap, "tonemap's pipeline");
  }

} // namespace

int main()
{
  checkValidity();
  checkSinglePass();
  checkPlans();
  checkPingPongNeed();
  checkPingPongOrder();
  checkNames();

  if (g_failures == 0)
  {
    std::cout << "postChain: " << g_checks << " checks passed\n";
    return 0;
  }

  std::cout << "postChain: " << g_failures << " of " << g_checks << " checks failed\n";
  return 1;
}
