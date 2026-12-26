// Headless check of the alpha rule of the blend states that draw into the scene or a view: what is opaque stays
// opaque. It also reads the pipelines' sources, so a state no case covers fails. No engine, no GPU: ctest runs this.
#include "components/pipelines/implementations/common/GraphicsPipelineStates.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <regex>
#include <set>
#include <string>

namespace {

  float factorValue(const vk::BlendFactor factor,
                    const float sourceAlpha)
  {
    switch (factor)
    {
      case vk::BlendFactor::eZero: return 0.0f;
      case vk::BlendFactor::eOne: return 1.0f;
      case vk::BlendFactor::eSrcAlpha: return sourceAlpha;
      case vk::BlendFactor::eOneMinusSrcAlpha: return 1.0f - sourceAlpha;
      default: return std::nanf("");
    }
  }

  // Whether an opaque destination keeps alpha 1 under the state, whatever the source's alpha
  bool keepsOpaque(const vk::PipelineColorBlendStateCreateInfo& state)
  {
    const vk::PipelineColorBlendAttachmentState& attachment = *state.pAttachments;

    if (!attachment.blendEnable)
    {
      return true;
    }

    bool opaque = attachment.alphaBlendOp == vk::BlendOp::eAdd;

    for (const float alpha : { 0.0f, 0.25f, 0.5f, 1.0f })
    {
      const float result = alpha * factorValue(attachment.srcAlphaBlendFactor, alpha)
                           + factorValue(attachment.dstAlphaBlendFactor, alpha);

      opaque = opaque && std::fabs(result - 1.0f) < 1e-6f;
    }

    return opaque;
  }

  // The blend states the pipelines name, without "colorBlendState"
  std::set<std::string> usedStates()
  {
    const std::regex use("gps::colorBlendState([A-Za-z]*)");
    std::set<std::string> names;

    for (const auto& entry : std::filesystem::recursive_directory_iterator(VKE_PIPELINES_DIR))
    {
      const auto extension = entry.path().extension();

      if (extension != ".h" && extension != ".cpp")
      {
        continue;
      }

      std::ifstream file(entry.path());
      const std::string source{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };

      for (std::sregex_iterator match(source.begin(), source.end(), use); match != std::sregex_iterator(); ++match)
      {
        names.insert((*match)[1].str());
      }
    }

    return names;
  }

} // namespace

int main()
{
  using namespace vke;

  struct Case {
    const vk::PipelineColorBlendStateCreateInfo& state;
    const char* name;
  };

  const Case cases[] {
    { gps::colorBlendStateTransparent, "Transparent" },
    { gps::colorBlendStateOverlay, "Overlay" },
    { gps::colorBlendStateFog, "Fog" },
    { gps::colorBlendStateParticleAdditive, "ParticleAdditive" },
  };

  // The plain and G-buffer states do not blend, Additive only adds the bloom's levels and Shadow has no color
  // attachment
  std::set<std::string> covered { "", "Additive", "GBuffer", "Shadow" };
  int failures = 0;

  for (const Case& c : cases)
  {
    covered.insert(c.name);

    if (!keepsOpaque(c.state))
    {
      ++failures;
      std::cout << "FAIL: " << c.name << " changes an opaque destination's alpha\n";
    }
  }

  const std::set<std::string> used = usedStates();

  if (!used.contains("Transparent"))
  {
    ++failures;
    std::cout << "FAIL: found no pipeline that uses colorBlendStateTransparent in " << VKE_PIPELINES_DIR << '\n';
  }

  for (const std::string& name : used)
  {
    if (!covered.contains(name))
    {
      ++failures;
      std::cout << "FAIL: a pipeline uses colorBlendState" << name << ", which no case covers\n";
    }
  }

  std::cout << std::size(cases) << " states, " << used.size() << " in use, " << failures << " failures\n";

  return failures == 0 ? 0 : 1;
}
