// Headless checks of the shipped blue noise texture and of the dither math (shaders/post/Dither.glsl, compiled as C++).
// `blueNoise --generate PATH` writes the texture instead. No engine, no GPU: ctest runs this.
#include "Generator.h"
#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The shader's include
namespace shader {
  using namespace glm;

#include "shaders/post/Dither.glsl"
} // namespace shader

namespace {

  using blueNoise::s_channels;
  using blueNoise::s_size;
  using blueNoise::s_texels;

  constexpr uint64_t s_seed = 1993;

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

  using Channel = std::vector<double>;

  // A channel's values less their mean
  Channel channelOf(const std::vector<uint8_t>& texels,
                    const int channel)
  {
    Channel values(s_texels);
    double mean = 0.0;

    for (int i = 0; i < s_texels; ++i)
    {
      values[i] = texels[static_cast<size_t>(i) * s_channels + channel];
      mean += values[i] / s_texels;
    }

    for (double& value : values)
    {
      value -= mean;
    }

    return values;
  }

  double dot(const Channel& a,
             const Channel& b)
  {
    double sum = 0.0;

    for (int i = 0; i < s_texels; ++i)
    {
      sum += a[i] * b[i];
    }

    return sum;
  }

  double power(const Channel& values,
               const int u,
               const int v)
  {
    double re = 0.0;
    double im = 0.0;

    for (int i = 0; i < s_texels; ++i)
    {
      const double angle = 2.0 * std::numbers::pi * ((u * (i % s_size) + v * (i / s_size)) % s_size) / s_size;

      re += values[i] * std::cos(angle);
      im += values[i] * std::sin(angle);
    }

    return re * re + im * im;
  }

  // The mean power of the frequencies up to 8 cycles across the texture, as a share of white noise's
  double lowFrequencyShare(const Channel& values)
  {
    double sum = 0.0;
    int count = 0;

    for (int v = -8; v <= 8; ++v)
    {
      for (int u = -8; u <= 8; ++u)
      {
        if ((u != 0 || v != 0) && u * u + v * v <= 64)
        {
          sum += power(values, u, v);
          ++count;
        }
      }
    }

    return sum / count / dot(values, values);
  }

  constexpr double s_maxLowFrequencyShare = 0.02;

  // The same values in a random order
  std::vector<uint8_t> shuffled(std::vector<uint8_t> texels)
  {
    blueNoise::Random random(7);

    for (int channel = 0; channel < s_channels; ++channel)
    {
      for (int i = s_texels - 1; i > 0; --i)
      {
        const int j = static_cast<int>(random.below(i + 1));

        std::swap(texels[static_cast<size_t>(i) * s_channels + channel],
                  texels[static_cast<size_t>(j) * s_channels + channel]);
      }
    }

    return texels;
  }

  void testHistograms(const std::vector<uint8_t>& texels)
  {
    for (int channel = 0; channel < s_channels; ++channel)
    {
      std::array<int, 256> counts {};

      for (int i = 0; i < s_texels; ++i)
      {
        ++counts[texels[static_cast<size_t>(i) * s_channels + channel]];
      }

      bool uniform = true;

      for (const int count : counts)
      {
        uniform = uniform && count == s_texels / 256;
      }

      check(uniform, "channel " + std::to_string(channel) + " holds every value equally often");
    }
  }

  void testSpectrum(const std::vector<uint8_t>& texels)
  {
    const std::vector<uint8_t> white = shuffled(texels);

    for (int channel = 0; channel < s_channels; ++channel)
    {
      const std::string name = "channel " + std::to_string(channel);

      check(lowFrequencyShare(channelOf(texels, channel)) < s_maxLowFrequencyShare,
            name + " has little low frequency energy");
      check(lowFrequencyShare(channelOf(white, channel)) > s_maxLowFrequencyShare,
            name + " shuffled fails the low frequency bound (control)");
    }
  }

  void testCorrelation(const std::vector<uint8_t>& texels)
  {
    for (int a = 0; a < s_channels; ++a)
    {
      for (int b = a + 1; b < s_channels; ++b)
      {
        const Channel first = channelOf(texels, a);
        const Channel second = channelOf(texels, b);
        const double correlation = dot(first, second) / std::sqrt(dot(first, first) * dot(second, second));

        check(std::fabs(correlation) < 0.08,
              "channels " + std::to_string(a) + " and " + std::to_string(b) + " are uncorrelated");
      }
    }
  }

  // Neighbors across the wrapping edges differ as much as neighbors inside, so tiles show no seam
  void testTiling(const std::vector<uint8_t>& texels)
  {
    double inside = 0.0;
    double across = 0.0;

    for (int channel = 0; channel < s_channels; ++channel)
    {
      const Channel values = channelOf(texels, channel);

      for (int i = 0; i < s_texels; ++i)
      {
        const int x = i % s_size;
        const int y = i / s_size;
        const double right = std::fabs(values[i] - values[y * s_size + (x + 1) % s_size]);
        const double down = std::fabs(values[i] - values[(y + 1) % s_size * s_size + x]);

        (x == s_size - 1 ? across : inside) += right;
        (y == s_size - 1 ? across : inside) += down;
      }
    }

    const double acrossPairs = 2.0 * s_size * s_channels;
    const double insidePairs = 2.0 * s_texels * s_channels - acrossPairs;
    const double ratio = (across / acrossPairs) / (inside / insidePairs);

    check(ratio > 0.9 && ratio < 1.1, "neighbors differ across the edges as they do inside");
  }

  std::vector<uint8_t> readFile(const char* path)
  {
    std::ifstream file(path, std::ios::binary);

    return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
  }

  void testAsset()
  {
    const std::vector<uint8_t> file = readFile(VKE_BLUE_NOISE_ASSET);
    const std::vector<uint8_t> header { s_size, 0, 0, 0, s_size, 0, 0, 0, 1, 0, 0, 0 };
    const size_t size = header.size() + static_cast<size_t>(s_texels) * s_channels;

    check(file.size() == size, "the texture holds its header and 64 x 64 x 1 RGBA texels");

    if (file.size() != size)
    {
      return;
    }

    const auto data = file.begin() + static_cast<std::ptrdiff_t>(header.size());

    check(std::vector<uint8_t>(file.begin(), data) == header, "the header says 64 x 64 x 1");

    const std::vector<uint8_t> texels(data, file.end());

    check(texels == blueNoise::generate(s_seed), "the texture is what --generate writes");

    testHistograms(texels);
    testSpectrum(texels);
    testCorrelation(texels);
    testTiling(texels);
  }

  float noiseValue(const int stored)
  {
    return shader::triangularNoise(glm::vec3(static_cast<float>(stored) / 255.0f)).x;
  }

  void testTriangularNoise()
  {
    bool ordered = true;
    bool inside = true;
    double sum = 0.0;
    double squares = 0.0;

    for (int i = 0; i < 256; ++i)
    {
      const float n = noiseValue(i);

      ordered = ordered && (i == 0 || n > noiseValue(i - 1));
      inside = inside && n > -1.0f && n < 1.0f;
      sum += n;
      squares += static_cast<double>(n) * n;
    }

    check(ordered, "the triangular noise keeps the order");
    check(inside, "the triangular noise is inside (-1, 1)");
    check(std::fabs(sum / 256.0) < 1e-6, "the triangular noise has a mean of 0");
    check(std::fabs(squares / 256.0 - 1.0 / 6.0) < 0.005, "the triangular noise has the variance 1/6");
  }

  // The mean 8-bit value of a color over every noise value, and whether no output left [0, 1]
  std::pair<double, bool> ditheredMean(const float color)
  {
    double sum = 0.0;
    bool inside = true;

    for (int i = 0; i < 256; ++i)
    {
      const float noise = static_cast<float>(i) / 255.0f;
      const float out = shader::ditherToDisplay(glm::vec3(color), glm::vec3(noise)).x;

      inside = inside && out >= 0.0f && out <= 1.0f;
      sum += std::round(255.0 * out);
    }

    return { sum / 256.0, inside };
  }

  void testDither()
  {
    double worst = 0.0;
    double worstUndithered = 0.0;
    bool inside = true;

    for (int i = 0; i <= 25300; ++i)
    {
      const float color = (1.0f + static_cast<float>(i) / 100.0f) / 255.0f;
      const auto [mean, stayed] = ditheredMean(color);

      worst = std::max(worst, std::fabs(mean - 255.0 * color));
      worstUndithered = std::max(worstUndithered, std::fabs(std::round(255.0 * color) - 255.0 * color));
      inside = inside && stayed;
    }

    check(worst < 0.01, "the dithered mean is the color, from 1/255 to 254/255");
    check(worstUndithered > 0.4, "the undithered value is not (control)");

    for (int i = 0; i <= 1000; ++i)
    {
      const float near = static_cast<float>(i) / 1000.0f / 255.0f;

      inside = inside && ditheredMean(near).second && ditheredMean(1.0f - near).second;
    }

    check(inside, "no dithered value leaves [0, 1]");
    check(ditheredMean(0.0f).first == 0.0, "black stays black");
    check(ditheredMean(1.0f).first == 255.0, "white stays white");
    check(ditheredMean(0.1f / 255.0f).first == 0.0, "a color near black is not brightened");
  }

} // namespace

int main(const int argc,
         char** argv)
{
  if (argc > 1)
  {
    if (argc != 3 || std::string_view(argv[1]) != "--generate"
        || !blueNoise::writeTexture(argv[2], blueNoise::generate(s_seed)))
    {
      std::cerr << "usage: blueNoise [--generate PATH]\n";
      return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
  }

  testAsset();
  testTriangularNoise();
  testDither();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
