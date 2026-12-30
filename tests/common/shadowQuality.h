#ifndef VKE_TESTS_SHADOWQUALITY_H
#define VKE_TESTS_SHADOWQUALITY_H

#include <source/EngineConfig.h>
#include <cstdint>
#include <istream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

// The value after argv[i] as a number of T, moving i on to it
template <typename T>
T parseShadowNumber(const int argc,
                    char** argv,
                    int& i)
{
  const std::string flag = argv[i];
  std::istringstream text(i + 1 < argc ? argv[++i] : "");
  T value {};

  if (!(text >> value) || !(text >> std::ws).eof())
  {
    throw std::invalid_argument(flag + " needs a number");
  }

  return value;
}

// Reads --shadow-size N (all kinds of map), --max-cascades N, --shadow-samples 1|4|16, --min-caster-texels F and
// --no-specular into the engine's settings, which refuses values it does not take; false for any other flag
inline bool parseShadowQualityFlag(const int argc,
                                   char** argv,
                                   int& i,
                                   vke::ShadowQuality& quality,
                                   vke::LightingDetail& detail)
{
  const std::string_view flag = argv[i];

  if (flag == "--shadow-size")
  {
    const auto size = parseShadowNumber<uint32_t>(argc, argv, i);
    quality.pointMapSize = quality.spotMapSize = quality.directionalMapSize = size;
  }
  else if (flag == "--max-cascades")
  {
    quality.maxCascades = parseShadowNumber<uint32_t>(argc, argv, i);
  }
  else if (flag == "--shadow-samples")
  {
    quality.filterSamples = parseShadowNumber<uint32_t>(argc, argv, i);
  }
  else if (flag == "--min-caster-texels")
  {
    quality.minCasterTexels = parseShadowNumber<float>(argc, argv, i);
  }
  else if (flag == "--no-specular")
  {
    detail = vke::LightingDetail::noSpecular;
  }
  else
  {
    return false;
  }

  return true;
}

#endif //VKE_TESTS_SHADOWQUALITY_H
