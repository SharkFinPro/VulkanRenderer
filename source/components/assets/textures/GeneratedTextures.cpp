#include "GeneratedTextures.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace {

  // A constant texture needs exactly one texel; sampling it at any level of
  // detail gives the same value.
  vke::GeneratedTexture solid(const uint8_t red, const uint8_t green, const uint8_t blue)
  {
    return { .width = 1, .height = 1, .pixels = { red, green, blue, 255 } };
  }

  // d'Eon and Luebke's six-Gaussian fit to the diffusion profile of human skin.
  // Variances in mm^2, weights per RGB channel. Red scatters furthest by a wide
  // margin, which is why the dark end of a high-curvature row is nearly pure red.
  struct ProfileTerm {
    double variance;
    std::array<double, 3> weights;
  };

  constexpr std::array<ProfileTerm, 6> SKIN_PROFILE {{
    { 0.0064, { 0.233, 0.455, 0.649 } },
    { 0.0484, { 0.100, 0.336, 0.344 } },
    { 0.1870, { 0.118, 0.198, 0.000 } },
    { 0.5670, { 0.113, 0.007, 0.007 } },
    { 1.9900, { 0.358, 0.004, 0.000 } },
    { 7.4100, { 0.078, 0.000, 0.000 } }
  }};

  // Highest curvature the lookup resolves, in 1/metre. 120 corresponds to a
  // radius of about 8 mm -- roughly a finger.
  //
  // **Must match MAX_SKIN_CURVATURE in shaders/common/PBR.glsl.**
  constexpr double MAX_CURVATURE = 120.0;

  // How far light travels through the skin, in mm; the profile above is
  // normalised to roughly 1 mm, so this stretches it.
  //
  // Deliberately above physical: real skin scatters 1-3 mm, at which scale the
  // effect is nearly invisible on a smooth form. An artist control elsewhere.
  constexpr double SCATTER_MM = 8.0;

  constexpr uint32_t LUT_SIZE = 64;
  constexpr int INTEGRATION_STEPS = 180;

  // The profile's response at a given distance across the surface.
  std::array<double, 3> diffusion(const double radiusMm)
  {
    std::array<double, 3> total { 0.0, 0.0, 0.0 };

    for (const auto& [variance, weights] : SKIN_PROFILE)
    {
      const double gaussian = std::exp(-(radiusMm * radiusMm) / (2.0 * variance))
                            / (2.0 * std::numbers::pi * variance);

      for (size_t channel = 0; channel < 3; channel++)
      {
        total[channel] += weights[channel] * gaussian;
      }
    }

    return total;
  }

  // One row of the lookup: the scattered diffuse response across all N.L for a
  // fixed surface curvature.
  std::vector<std::array<double, 3>> preintegrateRow(const double curvature)
  {
    std::vector<std::array<double, 3>> row(LUT_SIZE);

    // A flat surface scatters nothing sideways, so it stays Lambertian.
    if (curvature < 1e-6)
    {
      for (uint32_t texel = 0; texel < LUT_SIZE; texel++)
      {
        const double nDotL = static_cast<double>(texel) / (LUT_SIZE - 1) * 2.0 - 1.0;
        const double lambert = std::max(0.0, nDotL);

        row[texel] = { lambert, lambert, lambert };
      }

      return row;
    }

    const double radiusMm = 1000.0 / curvature;

    // The weights depend only on the offset angle, so they are computed once per
    // row rather than once per texel.
    std::array<std::pair<double, std::array<double, 3>>, INTEGRATION_STEPS> samples{};
    std::array<double, 3> totals { 0.0, 0.0, 0.0 };

    for (int step = 0; step < INTEGRATION_STEPS; step++)
    {
      const double offset = -std::numbers::pi
                          + 2.0 * std::numbers::pi * (step + 0.5) / INTEGRATION_STEPS;
      const double distance = std::abs(2.0 * radiusMm * std::sin(offset * 0.5));

      const auto weights = diffusion(distance / SCATTER_MM);

      samples[step] = { offset, weights };

      for (size_t channel = 0; channel < 3; channel++)
      {
        totals[channel] += weights[channel];
      }
    }

    for (uint32_t texel = 0; texel < LUT_SIZE; texel++)
    {
      const double nDotL = static_cast<double>(texel) / (LUT_SIZE - 1) * 2.0 - 1.0;
      const double theta = std::acos(std::clamp(nDotL, -1.0, 1.0));

      std::array<double, 3> scattered { 0.0, 0.0, 0.0 };

      for (const auto& [offset, weights] : samples)
      {
        const double lit = std::max(0.0, std::cos(theta + offset));

        for (size_t channel = 0; channel < 3; channel++)
        {
          scattered[channel] += lit * weights[channel];
        }
      }

      for (size_t channel = 0; channel < 3; channel++)
      {
        row[texel][channel] = totals[channel] > 0.0 ? scattered[channel] / totals[channel] : 0.0;
      }
    }

    return row;
  }

  uint8_t toByte(const double value)
  {
    return static_cast<uint8_t>(std::clamp(value, 0.0, 1.0) * 255.0);
  }

}

namespace vke::GeneratedTextures {

  GeneratedTexture flatNormal()
  {
    return solid(128, 128, 255);
  }

  GeneratedTexture neutralOrm()
  {
    return solid(255, 255, 255);
  }

  GeneratedTexture skinLut()
  {
    GeneratedTexture texture { .width = LUT_SIZE, .height = LUT_SIZE, .pixels = {} };

    texture.pixels.reserve(static_cast<size_t>(LUT_SIZE) * LUT_SIZE * 4);

    for (uint32_t v = 0; v < LUT_SIZE; v++)
    {
      const double curvature = static_cast<double>(v) / (LUT_SIZE - 1) * MAX_CURVATURE;

      for (const auto& texel : preintegrateRow(curvature))
      {
        texture.pixels.push_back(toByte(texel[0]));
        texture.pixels.push_back(toByte(texel[1]));
        texture.pixels.push_back(toByte(texel[2]));
        texture.pixels.push_back(255);
      }
    }

    return texture;
  }

} // namespace vke::GeneratedTextures
