// Headless checks of the G-buffer: the normal encoding (shaders/common/GBufferNormal.glsl, compiled as C++) through
// the two half floats of its image, which pipelines the pass takes, and which views want it and show it. No engine, no
// GPU: ctest runs this.
#include "components/pipelines/implementations/common/PipelineTypes.h"
#include "components/renderingManager/GBuffer.h"
#include "components/renderingManager/PostChain.h"
#include "components/renderingManager/PostProcess.h"
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/packing.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

// The shader's include
namespace shader {
  using namespace glm;

#include "shaders/common/GBufferNormal.glsl"
} // namespace shader

namespace {

  using vke::PipelineType;
  using vke::PostDebugView;
  using vke::PostPass;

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

  // The angle in radians between a unit normal and what it decodes to after the image's two half floats
  float storedError(const glm::vec3 normal)
  {
    const glm::vec2 stored = glm::unpackHalf2x16(glm::packHalf2x16(shader::encodeNormal(normal)));
    const glm::vec3 decoded = shader::decodeNormal(stored);

    // atan2 of the two, since acos of a dot near 1 loses the small angles
    return std::atan2(glm::length(glm::cross(normal, decoded)), glm::dot(normal, decoded));
  }

  // A half float's step in [0.5, 1) is 2^-11, so a code is off by at most 2^-12 a component. Unfolding the octahedron
  // stretches that by less than 3.
  constexpr float s_maxError = 3.0f * 1.41421356f / 4096.0f;

  void testDirections()
  {
    float worst = 0.0f;

    // A Fibonacci sphere, evenly over every direction
    constexpr int count = 200000;

    for (int i = 0; i < count; ++i)
    {
      const float z = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
      const float radius = std::sqrt(1.0f - z * z);
      const float angle = 2.39996323f * static_cast<float>(i);

      worst = std::max(worst, storedError({ radius * std::cos(angle), radius * std::sin(angle), z }));
    }

    std::cout << "worst angle over " << count << " directions: " << worst << " rad\n";
    check(worst < s_maxError, "every direction survives the encoding");
  }

  // The axes, the diagonals, and both sides of the fold (the equator) and of the seams of the lower hemisphere
  void testSpecialDirections()
  {
    float worst = 0.0f;

    for (const float x : { -1.0f, -1e-4f, 0.0f, 1e-4f, 1.0f })
    {
      for (const float y : { -1.0f, -1e-4f, 0.0f, 1e-4f, 1.0f })
      {
        for (const float z : { -1.0f, -1e-4f, 0.0f, 1e-4f, 1.0f })
        {
          if (x != 0.0f || y != 0.0f || z != 0.0f)
          {
            worst = std::max(worst, storedError(glm::normalize(glm::vec3(x, y, z))));
          }
        }
      }
    }

    check(worst < s_maxError, "the axes and the folds survive the encoding");
  }

  void testCodes()
  {
    check(shader::encodeNormal({ 0.0f, 0.0f, 1.0f }) == glm::vec2(0.0f), "+Z is the middle of the square");

    const glm::vec2 down = shader::encodeNormal({ 0.0f, 0.0f, -1.0f });
    check(std::fabs(down.x) == 1.0f && std::fabs(down.y) == 1.0f, "-Z is a corner of the square");

    check(shader::encodeNormal({ 0.0f, 0.0f, 0.0f }) == glm::vec2(0.0f), "a zero normal gives a code, not NaN");

    const glm::vec2 scaled = shader::encodeNormal({ 3.0f, -6.0f, -9.0f });
    const glm::vec2 unit = shader::encodeNormal(glm::normalize(glm::vec3(3.0f, -6.0f, -9.0f)));
    check(glm::length(scaled - unit) < 1e-6f, "the code does not depend on the length");
  }

  void testPipelines()
  {
    for (std::size_t i = 0; i < vke::pipelineTypeCount; ++i)
    {
      const auto type = static_cast<PipelineType>(i);
      const auto taken = vke::gbufferPipelineFor(type);
      const bool expected = type == PipelineType::object || type == PipelineType::volumeSurface;

      check(taken.has_value() == expected,
            std::string("the G-buffer takes object and volume surfaces alone: ")
              + std::string(vke::pipelineTypeName(type)));

      // Whatever it takes would otherwise be in the velocity prepass, so the two passes cover what the prepass did
      check(!taken || vke::velocityPipelineFor(type).has_value(), "what the G-buffer takes has a velocity variant");

      const bool hasVariant = vke::velocityPipelineFor(type).has_value();
      check(vke::velocityPassPipelineFor(type, false).has_value() == hasVariant
            && vke::velocityPassPipelineFor(type, true).has_value() == (hasVariant && !expected),
            "the velocity pass draws everything without a G-buffer, and with one only what it does not hold");
    }

    check(vke::gbufferPipelineFor(PipelineType::object) == PipelineType::gbufferObject
          && vke::gbufferPipelineFor(PipelineType::volumeSurface) == PipelineType::gbufferVolumeSurface,
          "each draws with its own G-buffer pipeline");
  }

  constexpr std::array s_gbufferViews { PostDebugView::gbufferColor, PostDebugView::gbufferSpecular,
                                        PostDebugView::gbufferNormal, PostDebugView::gbufferDepth };

  constexpr std::array s_otherViews { PostDebugView::none, PostDebugView::velocity, PostDebugView::lightTiles,
                                      PostDebugView::lightTilesWalked };

  void testWanted()
  {
    constexpr vke::ViewShading forward = vke::ViewShading::forward;
    vke::PostProcessSettings settings;

    check(!vke::gbufferWanted(settings, forward) && !vke::velocityWanted(settings, forward),
          "a forward view wants neither by default");

    settings.taa.enabled = true;
    settings.fog.enabled = true;
    settings.bloom.enabled = true;
    check(!vke::gbufferWanted(settings, forward), "no post effect wants a G-buffer");

    for (const PostDebugView view : s_otherViews)
    {
      settings = {};
      settings.debugView = view;
      check(!vke::gbufferWanted(settings, forward), "no other debug view wants a G-buffer");
    }

    for (const PostDebugView view : s_gbufferViews)
    {
      settings = {};
      settings.debugView = view;
      check(vke::gbufferWanted(settings, forward) && vke::velocityWanted(settings, forward)
            && vke::isValidPostProcessSettings(settings),
            "a G-buffer debug view is valid and wants the G-buffer, so velocity and depth too");
    }
  }

  void testChain()
  {
    for (const PostDebugView view : s_gbufferViews)
    {
      vke::PostProcessSettings settings;
      settings.taa.enabled = true;
      settings.bloom.enabled = true;
      settings.debugView = view;

      std::array<PostPass, vke::s_postPassCount> passes {};
      const std::size_t count = vke::buildPostChain(settings, passes);

      check(count == 1 && passes[0] == PostPass::gbufferDebug, "a G-buffer debug view is the only pass");
    }

    std::array<PostPass, vke::s_postPassCount> passes {};
    check(vke::buildPostChain(vke::PostChainOptions { .temporal = true, .bloom = true, .gbufferDebug = true }, passes)
          == 1 && passes[0] == PostPass::gbufferDebug, "it stands alone however the history and bloom are held");
    check(vke::postPassKind(PostPass::gbufferDebug) == vke::PostPassKind::final
          && vke::postPassPipeline(PostPass::gbufferDebug) == PipelineType::gbufferDebug, "it is a final pass");
  }

  // The debug shader picks its channel by the debug view's place after gbufferColor
  void testChannels()
  {
    std::ifstream file(VKE_GBUFFER_DEBUG_FRAG);
    std::stringstream buffer;
    buffer << file.rdbuf();
    const std::string shader = buffer.str();

    const std::array names { "channelColor", "channelSpecular", "channelNormal", "channelDepth" };

    for (std::size_t i = 0; i < names.size(); ++i)
    {
      const auto channel =
        static_cast<uint32_t>(s_gbufferViews[i]) - static_cast<uint32_t>(PostDebugView::gbufferColor);
      const std::string line = std::string("const uint ") + names[i] + " = " + std::to_string(i) + "u;";

      check(channel == i && shader.find(line) != std::string::npos, std::string("GBufferDebug.frag has ") + names[i]);
    }

    // The push block's fields in GBufferDebugPush's order, each of 4 bytes
    std::size_t place = shader.find("layout(push_constant)");

    for (const char* field : { "uint channel;", "float depthScale;", "float depthOffset;", "float farPlane;" })
    {
      place = place == std::string::npos ? place : shader.find(field, place);
      check(place != std::string::npos, std::string("GBufferDebug.frag's push block has, in order, ") + field);
    }

    check(offsetof(vke::GBufferDebugPush, channel) == 0 && offsetof(vke::GBufferDebugPush, depthScale) == 4
          && offsetof(vke::GBufferDebugPush, depthOffset) == 8 && offsetof(vke::GBufferDebugPush, farPlane) == 12
          && sizeof(vke::GBufferDebugPush) == 16, "and GBufferDebugPush places them so");
  }

} // namespace

int main()
{
  testDirections();
  testSpecialDirections();
  testCodes();
  testPipelines();
  testWanted();
  testChain();
  testChannels();

  std::cout << g_checks - g_failures << '/' << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
