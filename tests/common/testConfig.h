#ifndef VKE_TESTS_TESTCONFIG_H
#define VKE_TESTS_TESTCONFIG_H

#include <source/EngineConfig.h>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string_view>

// What --cache-dir names for this run, empty without it
inline std::filesystem::path& testCacheDirectory()
{
  static std::filesystem::path directory;

  return directory;
}

// What --compression says for this run, empty without it
inline std::optional<vke::TextureCompression>& testTextureCompression()
{
  static std::optional<vke::TextureCompression> compression;

  return compression;
}

// What --lighting-space says for this run, empty without it
inline std::optional<vke::LightingSpace>& testLightingSpace()
{
  static std::optional<vke::LightingSpace> space;

  return space;
}

// Takes a flag and its value out of the arguments. Returns the value, or null without the flag; one that lacks its value
// is left for the app to refuse.
inline const char* takeFlag(const std::string_view name,
                            int& argc,
                            char** argv)
{
  char** const end = argv + argc;
  char** const flag = std::find_if(argv, end, [name](const char* argument) { return std::string_view(argument) == name; });

  if (end - flag < 2)
  {
    return nullptr;
  }

  const char* const value = flag[1];
  std::copy(flag + 2, end, flag);
  argc -= 2;

  return value;
}

[[noreturn]] inline void refuseArguments(const std::string_view reason)
{
  std::cerr << reason << std::endl;
  std::exit(EXIT_FAILURE);
}

// Takes --lighting-space display|linear out of the arguments, ending the program on another space
inline void takeLightingSpaceFlag(int& argc,
                                  char** argv)
{
  if (const char* const space = takeFlag("--lighting-space", argc, argv))
  {
    const std::string_view name(space);

    if (name != "display" && name != "linear")
    {
      refuseArguments("--lighting-space takes display or linear");
    }

    testLightingSpace() = name == "linear" ? vke::LightingSpace::linear : vke::LightingSpace::display;
  }
  else if (std::string_view(argv[argc - 1]) == "--lighting-space")
  {
    refuseArguments("--lighting-space needs a value: display or linear");
  }
}

// Takes --cache-dir DIR, --compression none|fast and --lighting-space display|linear out of the arguments, so that every
// app has the flags whatever else it reads. Ends the program on another value. For the start of main.
inline void takeSharedFlags(int& argc,
                            char** argv)
{
  takeLightingSpaceFlag(argc, argv);

  if (const char* const directory = takeFlag("--cache-dir", argc, argv))
  {
    testCacheDirectory() = directory;
  }

  if (const char* const compression = takeFlag("--compression", argc, argv))
  {
    const std::string_view mode(compression);

    if (mode != "none" && mode != "fast")
    {
      refuseArguments("--compression takes none or fast");
    }

    testTextureCompression() = mode == "fast" ? vke::TextureCompression::fast : vke::TextureCompression::none;
  }
  // Not every app looks at what it does not know
  else if (std::string_view(argv[argc - 1]) == "--compression")
  {
    refuseArguments("--compression needs a value: none or fast");
  }
}

// Every test app makes its engine from this. The derived data cache is off unless --cache-dir says where it goes: with the
// user's own, a run would depend on those before it and leave gigabytes of test data in the user's profile.
[[nodiscard]] inline vke::EngineConfig testConfig(vke::EngineConfig config)
{
  config.assets.cache.enabled = !testCacheDirectory().empty();
  config.assets.cache.directory = testCacheDirectory();

  config.assets.textureCompression = testTextureCompression().value_or(config.assets.textureCompression);

  config.rendering.lightingSpace = testLightingSpace().value_or(config.rendering.lightingSpace);

  return config;
}

#endif //VKE_TESTS_TESTCONFIG_H
