// Headless checks of telling a rigged model file from a plain one. FixtureChecks.cpp writes the fixtures to a temp
// directory. No engine, no GPU: ctest runs this.
#include "RigChecks.h"
#include <exception>
#include <filesystem>
#include <iostream>
#include <random>
#include <string>
#include <system_error>

int main()
{
  using namespace rigTest;

  const auto directory = std::filesystem::temp_directory_path() /
    ("vke_riggedModelImport_" + std::to_string(std::random_device {}()));
  std::filesystem::create_directories(directory);

  try
  {
    checkFixtureFiles(directory);
  }
  catch (const std::exception& e)
  {
    std::cout << "FAIL: unexpected exception: " << e.what() << '\n';
    ++g_failures;
  }

  std::error_code ignored;
  std::filesystem::remove_all(directory, ignored);

  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
