// Headless check of the alpha rule of the blend states that draw into the scene or a view: what is opaque stays
// opaque. No engine, no GPU: ctest runs this.
#include "components/pipelines/implementations/common/GraphicsPipelineStates.h"
#include <cmath>
#include <iostream>
#include <iterator>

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

} // namespace

int main()
{
  using namespace vke;

  struct Case {
    const vk::PipelineColorBlendStateCreateInfo& state;
    const char* name;
  };

  // colorBlendStateAdditive is left out: it only adds the bloom's levels
  const Case cases[] {
    { gps::colorBlendStateTransparent, "transparent" },
    { gps::colorBlendStateOverlay, "overlay" },
    { gps::colorBlendStateFog, "fog" },
    { gps::colorBlendStateParticleAdditive, "particle additive" },
  };

  int failures = 0;

  for (const Case& c : cases)
  {
    if (!keepsOpaque(c.state))
    {
      ++failures;
      std::cout << "FAIL: " << c.name << " changes an opaque destination's alpha\n";
    }
  }

  std::cout << std::size(cases) << " checks, " << failures << " failures\n";

  return failures == 0 ? 0 : 1;
}
