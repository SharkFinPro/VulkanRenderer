#ifndef VKE_TESTS_TESTCONFIG_H
#define VKE_TESTS_TESTCONFIG_H

#include <source/EngineConfig.h>
#include <algorithm>
#include <filesystem>
#include <string_view>

// What --cache-dir names for this run, empty without it
inline std::filesystem::path& testCacheDirectory()
{
  static std::filesystem::path directory;

  return directory;
}

// Whether --compression fast was given for this run
inline vke::TextureCompression& testTextureCompression()
{
  static vke::TextureCompression compression = vke::TextureCompression::none;

  return compression;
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

// Takes --cache-dir DIR and --compression none|fast out of the arguments, so that every app has the flags whatever else
// it reads. For the start of main.
inline void takeCacheFlag(int& argc,
                          char** argv)
{
  if (const char* const directory = takeFlag("--cache-dir", argc, argv))
  {
    testCacheDirectory() = directory;
  }

  if (const char* const compression = takeFlag("--compression", argc, argv))
  {
    const std::string_view mode(compression);

    testTextureCompression() = mode == "fast" ? vke::TextureCompression::fast : vke::TextureCompression::none;
  }
}

// Every test app makes its engine from this. The derived data cache is off unless --cache-dir says where it goes: with the
// user's own, a run would depend on those before it and leave gigabytes of test data in the user's profile.
[[nodiscard]] inline vke::EngineConfig testConfig(vke::EngineConfig config)
{
  config.assets.cache.enabled = !testCacheDirectory().empty();
  config.assets.cache.directory = testCacheDirectory();

  if (testTextureCompression() != vke::TextureCompression::none)
  {
    config.assets.textureCompression = testTextureCompression();
  }

  return config;
}

#endif //VKE_TESTS_TESTCONFIG_H
