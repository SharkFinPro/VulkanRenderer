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

// Takes --cache-dir DIR out of the arguments, so that every app has the flag whatever else it reads. For the start of
// main.
inline void takeCacheFlag(int& argc,
                          char** argv)
{
  char** const end = argv + argc;
  char** const flag = std::find_if(argv, end, [](const char* argument) {
    return std::string_view(argument) == "--cache-dir";
  });

  // Without a directory it is left for the app to refuse
  if (end - flag < 2)
  {
    return;
  }

  testCacheDirectory() = flag[1];
  std::copy(flag + 2, end, flag);
  argc -= 2;
}

// Every test app makes its engine from this. The derived data cache is off unless --cache-dir says where it goes: with the
// user's own, a run would depend on those before it and leave gigabytes of test data in the user's profile.
[[nodiscard]] inline vke::EngineConfig testConfig(vke::EngineConfig config)
{
  config.assets.cache.enabled = !testCacheDirectory().empty();
  config.assets.cache.directory = testCacheDirectory();

  return config;
}

#endif //VKE_TESTS_TESTCONFIG_H
