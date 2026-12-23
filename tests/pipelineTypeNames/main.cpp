// Headless checks of pipelineTypeName and pipelineTypeCount, which name pipelines in captures from the same list that
// declares the enumerators, and of isObjectPipeline and requireObjectPipeline, which decide what renderObject accepts.
// No engine, no GPU: ctest runs this.
#include "source/components/pipelines/implementations/common/PipelineTypes.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <set>
#include <stdexcept>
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

  // Written out here, in enum order, so a change to the header's list has to be made twice
  constexpr std::array g_objectPipelines {
    vke::PipelineType::bumpyCurtain,
    vke::PipelineType::crosses,
    vke::PipelineType::curtain,
    vke::PipelineType::cubeMap,
    vke::PipelineType::ellipticalDots,
    vke::PipelineType::magnifyWhirlMosaic,
    vke::PipelineType::noisyEllipticalDots,
    vke::PipelineType::object,
    vke::PipelineType::texturedPlane,
    vke::PipelineType::snake
  };

  static_assert(vke::isObjectPipeline(vke::PipelineType::object));
  static_assert(!vke::isObjectPipeline(vke::PipelineType::shadow));

  [[nodiscard]] bool contains(const std::string& text,
                              const std::string& part)
  {
    return text.find(part) != std::string::npos;
  }

  [[nodiscard]] std::string acceptedList()
  {
    std::string list;

    for (const auto pipelineType : g_objectPipelines)
    {
      list += list.empty() ? "" : ", ";
      list += vke::pipelineTypeName(pipelineType);
    }

    return list;
  }

  // The message of the std::invalid_argument requireObjectPipeline throws, or empty when it throws nothing
  [[nodiscard]] std::string refusal(const vke::PipelineType pipelineType)
  {
    try
    {
      vke::requireObjectPipeline(pipelineType, "Caller::draw");
    }
    catch (const std::invalid_argument& error)
    {
      return error.what();
    }

    return {};
  }

  void checkRefusal(const vke::PipelineType pipelineType)
  {
    const auto message = refusal(pipelineType);
    const auto name = vke::pipelineTypeName(pipelineType);
    const auto shown = name.empty() ? std::to_string(static_cast<int>(pipelineType)) : std::string(name);

    check(contains(message, "Caller::draw"), ("refusing " + shown + " names the function").c_str());
    check(contains(message, " " + shown + " "), ("refusing " + shown + " names the pipeline").c_str());

    if (vke::isVolumeSurfacePipeline(pipelineType))
    {
      check(contains(message, "renderVolumeSurface"), ("refusing " + shown + " points to surfaces").c_str());
    }
    else
    {
      check(contains(message, acceptedList()), ("refusing " + shown + " lists the accepted types").c_str());
    }
  }

  void checkObjectPipeline(const vke::PipelineType pipelineType)
  {
    const bool expected = std::ranges::find(g_objectPipelines, pipelineType) != g_objectPipelines.end();
    const auto value = std::to_string(static_cast<int>(pipelineType));

    check(vke::isObjectPipeline(pipelineType) == expected, ("isObjectPipeline for value " + value).c_str());

    if (expected)
    {
      check(refusal(pipelineType).empty(), ("value " + value + " is accepted").c_str());
    }
    else
    {
      checkRefusal(pipelineType);
    }
  }

  void checkObjectPipelines()
  {
    for (size_t i = 0; i <= vke::pipelineTypeCount; ++i)
    {
      checkObjectPipeline(static_cast<vke::PipelineType>(i));
    }

    checkObjectPipeline(static_cast<vke::PipelineType>(-1));
    checkObjectPipeline(static_cast<vke::PipelineType>(1000));
  }

  // What a scene pipeline needs, as far as the header can tell
  void checkScenePipelineProperties()
  {
    for (size_t i = 0; i < vke::pipelineTypeCount; ++i)
    {
      const auto pipelineType = static_cast<vke::PipelineType>(i);
      const auto variant = vke::velocityPipelineFor(pipelineType);

      check(!variant || !vke::isObjectPipeline(variant->type), "no velocity variant is an object pipeline");
      check(!vke::isObjectPipeline(pipelineType) || !vke::isVolumeSurfacePipeline(pipelineType),
            "no object pipeline is a volume surface pipeline");
    }
  }

} // namespace

int main()
{
  checkNames();
  checkSpellings();
  checkObjectPipelines();
  checkScenePipelineProperties();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
