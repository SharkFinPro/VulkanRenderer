// Headless checks of the object pipelines' parameters: their defaults, resolving them for a pipeline, the frame's list
// of distinct ones and the push blocks built from them, against the shaders' declarations. No engine, no GPU: ctest
// runs this.
#include "components/renderingManager/renderer3D/PipelineParameters.h"
#include "components/renderingManager/renderer3D/Renderer3DPushConstants.h"
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <regex>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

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

  // Against every field spelled out, which the defaulted operator== compares
  void testDefaults()
  {
    check(vke::BumpyCurtainParameters{} == vke::BumpyCurtainParameters {
            .amplitude = 0.1f, .period = 1.0f, .shininess = 10.0f, .noiseAmplitude = 0.5f, .noiseFrequency = 1.0f },
          "bumpy curtain defaults");

    check(vke::CrossesParameters{} == vke::CrossesParameters {
            .quantize = 50.0f, .size = 0.01f, .shininess = 10.0f, .blueDepth = 4.4f, .redDepth = 1.0f, .level = 1,
            .useChromaDepth = false },
          "crosses defaults");

    check(vke::CubeMapParameters{} == vke::CubeMapParameters {
            .mix = 0.0f, .refractionIndex = 1.4f, .whiteMix = 0.2f, .noiseAmplitude = 0.0f, .noiseFrequency = 0.1f },
          "cube map defaults");

    check(vke::CurtainParameters{} == vke::CurtainParameters { .amplitude = 0.1f, .period = 1.0f, .shininess = 10.0f },
          "curtain defaults");

    check(vke::EllipticalDotsParameters{} == vke::EllipticalDotsParameters {
            .shininess = 10.0f, .sDiameter = 0.025f, .tDiameter = 0.025f, .blendFactor = 0.0f },
          "elliptical dots defaults");

    check(vke::MagnifyWhirlMosaicParameters{} == vke::MagnifyWhirlMosaicParameters {
            .lensS = 0.5f, .lensT = 0.5f, .lensRadius = 0.25f, .magnification = 1.0f, .whirl = 0.0f,
            .mosaic = 0.001f },
          "magnify whirl mosaic defaults");

    check(vke::NoisyEllipticalDotsParameters{} == vke::NoisyEllipticalDotsParameters {
            .shininess = 10.0f, .sDiameter = 0.025f, .tDiameter = 0.025f, .blendFactor = 0.0f, .noiseAmplitude = 0.5f,
            .noiseFrequency = 1.0f },
          "noisy elliptical dots defaults");

    check(vke::SnakeParameters{} == vke::SnakeParameters { .wiggle = 0.0f }, "snake defaults");
  }

  // What each pipeline type resolves no parameters to
  vke::PipelineParameters expectedDefaults(const vke::PipelineType type)
  {
    const std::vector<std::pair<vke::PipelineType, vke::PipelineParameters>> withParameters {
      { vke::PipelineType::bumpyCurtain, vke::BumpyCurtainParameters{} },
      { vke::PipelineType::crosses, vke::CrossesParameters{} },
      { vke::PipelineType::cubeMap, vke::CubeMapParameters{} },
      { vke::PipelineType::curtain, vke::CurtainParameters{} },
      { vke::PipelineType::ellipticalDots, vke::EllipticalDotsParameters{} },
      { vke::PipelineType::magnifyWhirlMosaic, vke::MagnifyWhirlMosaicParameters{} },
      { vke::PipelineType::noisyEllipticalDots, vke::NoisyEllipticalDotsParameters{} },
      { vke::PipelineType::snake, vke::SnakeParameters{} }
    };

    const auto found = std::ranges::find(withParameters, type,
                                         &std::pair<vke::PipelineType, vke::PipelineParameters>::first);

    return found == withParameters.end() ? vke::PipelineParameters{} : found->second;
  }

  // The message of the std::invalid_argument resolving throws, or empty when it does not
  std::string mismatchMessage(const vke::PipelineType type,
                              const vke::PipelineParameters& parameters)
  {
    try
    {
      [[maybe_unused]] const auto resolved = vke::resolvePipelineParameters(type, parameters);
    }
    catch (const std::invalid_argument& e)
    {
      return e.what();
    }

    return {};
  }

  void testResolve()
  {
    for (std::size_t i = 0; i < vke::pipelineTypeCount; ++i)
    {
      const auto type = static_cast<vke::PipelineType>(i);
      const std::string name(vke::pipelineTypeName(type));
      const vke::PipelineParameters defaults = expectedDefaults(type);

      check(vke::resolvePipelineParameters(type, {}) == defaults, name + " resolves no parameters to its defaults");

      // Every struct passes for its own pipeline and throws for any other
      vke::PipelineParameters other = vke::CurtainParameters { .amplitude = 2.0f };

      if (std::holds_alternative<vke::CurtainParameters>(defaults))
      {
        check(vke::resolvePipelineParameters(type, other) == other, name + " keeps its own parameters");
        other = vke::SnakeParameters { .wiggle = 2.0f };
      }

      check(mismatchMessage(type, other).find(name) != std::string::npos,
            name + " refuses another pipeline's parameters and names itself");

      if (!std::holds_alternative<std::monostate>(defaults))
      {
        check(vke::resolvePipelineParameters(type, defaults) == defaults, name + " passes a match through");
      }
    }
  }

  vke::PipelineParameters wiggle(const int value)
  {
    return vke::SnakeParameters { .wiggle = static_cast<float>(value) };
  }

  void testList()
  {
    vke::PipelineParameterList list;

    check(list.add({}) == 0 && std::holds_alternative<std::monostate>(list[0]), "no parameters is entry 0");

    const uint32_t first = list.add(wiggle(1));
    const uint32_t second = list.add(wiggle(2));

    check(first != 0 && second != first, "different parameters get their own entries");
    check(list.add(wiggle(1)) == first && list.add(wiggle(2)) == second, "equal parameters share an entry");
    check(list[first] == wiggle(1) && list[second] == wiggle(2), "an entry holds what was added");
    check(list.add(vke::CurtainParameters{}) != list.add(vke::BumpyCurtainParameters{}),
          "different structs get their own entries");

    constexpr int lookBack = vke::PipelineParameterList::s_lookBack;

    list.clear();
    const uint32_t kept = list.add(wiggle(0));

    for (int i = 1; i < lookBack; ++i)
    {
      [[maybe_unused]] const uint32_t index = list.add(wiggle(i));
    }

    check(list.add(wiggle(0)) == kept, "an entry among the last ones is found");

    [[maybe_unused]] const uint32_t index = list.add(wiggle(lookBack));

    check(list.add(wiggle(0)) != kept, "an entry further back is not looked for");
    check(list.add({}) == 0, "no parameters stays entry 0 however many follow it");

    const std::size_t capacity = list.capacity();
    list.clear();

    check(list.size() == 1 && list.capacity() == capacity, "clear keeps the storage");
  }

  // The names and std430 offsets of the fields in a shader's push constant block
  std::vector<std::pair<std::string, std::size_t>> shaderBlock(const std::string& file)
  {
    std::ifstream stream(VKE_SHADER_DIR + file);
    const std::string source((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());

    const std::size_t head = source.find("push_constant");
    const std::size_t open = source.find('{', head);
    const std::size_t close = source.find('}', open);

    std::vector<std::pair<std::string, std::size_t>> fields;

    if (head == std::string::npos || open == std::string::npos || close == std::string::npos)
    {
      return fields;
    }

    const std::string body = source.substr(open + 1, close - open - 1);
    const std::regex field(R"((float|int|uint|vec3)\s+(\w+)\s*;)");
    std::size_t offset = 0;

    for (std::sregex_iterator it(body.begin(), body.end(), field); it != std::sregex_iterator(); ++it)
    {
      const bool isVector = (*it)[1] == "vec3";

      offset = isVector ? (offset + 15) / 16 * 16 : offset;
      fields.emplace_back((*it)[2], offset);
      offset += isVector ? 12 : 4;
    }

    return fields;
  }

  void checkBlock(const std::vector<std::string>& files,
                  const std::vector<std::pair<std::string, std::size_t>>& expected)
  {
    for (const std::string& file : files)
    {
      check(shaderBlock(file) == expected, file + "'s push block has the C++ layout");
    }
  }

  void testGeometryLayouts()
  {
    using Bumpy = vke::BumpyCurtainPushConstant;
    using Curtain = vke::CurtainPushConstant;
    using Crosses = vke::CrossesPushConstant;

    checkBlock({ "renderObject/BumpyCurtain.frag" },
               { { "amplitude", offsetof(Bumpy, amplitude) }, { "period", offsetof(Bumpy, period) },
                 { "shininess", offsetof(Bumpy, shininess) }, { "noiseAmplitude", offsetof(Bumpy, noiseAmplitude) },
                 { "noiseFrequency", offsetof(Bumpy, noiseFrequency) } });

    checkBlock({ "renderObject/Curtain.frag", "common/CurtainDisplacement.glsl" },
               { { "amplitude", offsetof(Curtain, amplitude) }, { "period", offsetof(Curtain, period) },
                 { "shininess", offsetof(Curtain, shininess) } });

    checkBlock({ "renderObject/Crosses.geom", "renderObject/Crosses.frag" },
               { { "position", offsetof(Crosses, position) }, { "quantize", offsetof(Crosses, quantize) },
                 { "size", offsetof(Crosses, size) }, { "shininess", offsetof(Crosses, shininess) },
                 { "blueDepth", offsetof(Crosses, blueDepth) }, { "redDepth", offsetof(Crosses, redDepth) },
                 { "level", offsetof(Crosses, level) }, { "useChromaDepth", offsetof(Crosses, useChromaDepth) } });

    checkBlock({ "renderObject/Snake.vert", "renderObject/Snake.geom", "renderObject/Snake.frag" },
               { { "wiggle", offsetof(vke::SnakePushConstant, wiggle) } });
  }

  void testSurfaceLayouts()
  {
    using Cube = vke::CubeMapParameters;
    using Dots = vke::EllipticalDotsPushConstant;
    using Noisy = vke::NoisyEllipticalDotsPushConstant;
    using Lens = vke::MagnifyWhirlMosaicPushConstant;

    constexpr std::size_t cube = offsetof(vke::CubeMapPushConstant, parameters);

    checkBlock({ "renderObject/CubeMap.frag" },
               { { "position", offsetof(vke::CubeMapPushConstant, position) }, { "mix", cube + offsetof(Cube, mix) },
                 { "refractionIndex", cube + offsetof(Cube, refractionIndex) },
                 { "whiteMix", cube + offsetof(Cube, whiteMix) },
                 { "noiseAmplitude", cube + offsetof(Cube, noiseAmplitude) },
                 { "noiseFrequency", cube + offsetof(Cube, noiseFrequency) } });

    checkBlock({ "renderObject/EllipticalDots.frag" },
               { { "shininess", offsetof(Dots, shininess) }, { "sDiameter", offsetof(Dots, sDiameter) },
                 { "tDiameter", offsetof(Dots, tDiameter) }, { "blendFactor", offsetof(Dots, blendFactor) } });

    checkBlock({ "renderObject/NoisyEllipticalDots.frag" },
               { { "shininess", offsetof(Noisy, shininess) }, { "sDiameter", offsetof(Noisy, sDiameter) },
                 { "tDiameter", offsetof(Noisy, tDiameter) }, { "blendFactor", offsetof(Noisy, blendFactor) },
                 { "noiseAmplitude", offsetof(Noisy, noiseAmplitude) },
                 { "noiseFrequency", offsetof(Noisy, noiseFrequency) } });

    checkBlock({ "renderObject/MagnifyWhirlMosaic.frag" },
               { { "lensS", offsetof(Lens, lensS) }, { "lensT", offsetof(Lens, lensT) },
                 { "lensRadius", offsetof(Lens, lensRadius) }, { "magnification", offsetof(Lens, magnification) },
                 { "whirl", offsetof(Lens, whirl) }, { "mosaic", offsetof(Lens, mosaic) } });
  }

  void testBuiltBlocks()
  {
    const glm::vec3 viewPosition(1.0f, 2.0f, 3.0f);

    const vke::CrossesParameters crosses { .quantize = 2.0f, .size = 3.0f, .shininess = 4.0f, .blueDepth = 5.0f,
                                           .redDepth = 6.0f, .level = 2, .useChromaDepth = true };
    const vke::CrossesPushConstant crossesBlock = vke::makePushConstant(crosses, viewPosition);

    check(crossesBlock.position == glm::vec3(0.0f), "the crosses position stays zero");
    check(crossesBlock.quantize == 2.0f && crossesBlock.size == 3.0f && crossesBlock.shininess == 4.0f,
          "the crosses block takes its parameters");
    check(crossesBlock.blueDepth == 5.0f && crossesBlock.redDepth == 6.0f, "the crosses block takes its depths");
    check(crossesBlock.level == 2 && crossesBlock.useChromaDepth == 1, "the crosses block takes its integers");

    check(vke::makePushConstant(vke::CrossesParameters { .level = -1 }, viewPosition).level == 0 &&
          vke::makePushConstant(vke::CrossesParameters { .level = 30 }, viewPosition).level == 3,
          "the crosses level stays in the shader's range");

    const vke::CubeMapParameters cubeMap { .mix = 0.5f };
    const vke::CubeMapPushConstant cubeMapBlock = vke::makePushConstant(cubeMap, viewPosition);

    check(cubeMapBlock.position == viewPosition && cubeMapBlock.parameters == cubeMap,
          "the cube map block takes the view's position and its parameters");

    const vke::CurtainParameters curtain { .amplitude = 0.5f };

    check(vke::makePushConstant(curtain, viewPosition) == curtain, "a block of floats is the parameters");
  }

} // namespace

int main()
{
  testDefaults();
  testResolve();
  testList();
  testGeometryLayouts();
  testSurfaceLayouts();
  testBuiltBlocks();

  if (g_failures > 0)
  {
    std::cout << g_failures << " of " << g_checks << " checks failed\n";
    return EXIT_FAILURE;
  }

  std::cout << g_checks << " checks passed\n";
  return EXIT_SUCCESS;
}
