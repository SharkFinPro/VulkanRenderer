#ifndef VKE_TEST_RIGCHECKS_H
#define VKE_TEST_RIGCHECKS_H

#include <filesystem>
#include <iostream>
#include <string>

// What the checks of both source files share

namespace rigTest {

  inline int g_checks = 0;
  inline int g_failures = 0;

  inline void check(const bool condition,
                    const std::string& name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  inline std::string assetPath(const std::string& name)
  {
    return std::string(VKE_TEST_MODELS) + "/" + name;
  }

  // The checks of the files written to the directory
  void checkFixtureFiles(const std::filesystem::path& directory);

} // namespace rigTest

#endif //VKE_TEST_RIGCHECKS_H
