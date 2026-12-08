// Headless checks of pipelineTypeName and pipelineTypeCount, which name pipelines in captures from the same list that
// declares the enumerators. No engine, no GPU: ctest runs this.
#include "source/components/pipelines/implementations/common/PipelineTypes.h"
#include <cstdlib>
#include <iostream>
#include <set>
#include <string>

namespace {

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const char* name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  void checkNames()
  {
    std::set<std::string> seen;
    bool allNamed = true;
    bool allDistinct = true;

    for (size_t i = 0; i < vke::pipelineTypeCount; ++i)
    {
      const auto name = vke::pipelineTypeName(static_cast<vke::PipelineType>(i));

      allNamed = allNamed && !name.empty();
      allDistinct = allDistinct && seen.insert(std::string(name)).second;
    }

    check(allNamed, "every pipeline type has a name");
    check(allDistinct, "pipeline type names are distinct");
    check(vke::pipelineTypeCount == static_cast<size_t>(vke::PipelineType::volumeSurfaceOutlineMask) + 1,
          "the count follows the last enumerator");
    check(vke::pipelineTypeName(static_cast<vke::PipelineType>(vke::pipelineTypeCount)).empty(),
          "a value past the last enumerator has no name");
  }

  void checkSpellings()
  {
    check(vke::pipelineTypeName(vke::PipelineType::bumpyCurtain) == "bumpyCurtain", "the first name is its spelling");
    check(vke::pipelineTypeName(vke::PipelineType::object) == "object", "object is named object");
    check(vke::pipelineTypeName(vke::PipelineType::offscreenToSwapchain) == "offscreenToSwapchain",
          "offscreenToSwapchain is named as spelled");
    check(vke::pipelineTypeName(vke::PipelineType::volumeSurfaceOutlineMask) == "volumeSurfaceOutlineMask",
          "the last name is its spelling");
  }

} // namespace

int main()
{
  checkNames();
  checkSpellings();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
