// Headless checks of the ray recursion limit: the C++ constant matches the shader's, and every ray a ray tracing shader
// traces is guarded by it. No engine, no GPU: ctest runs this.
#include "source/components/physicalDevice/RayRecursion.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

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

  std::vector<std::string> readLines(const std::filesystem::path& path)
  {
    std::ifstream file(path);
    std::vector<std::string> lines;

    for (std::string line; std::getline(file, line);)
    {
      lines.push_back(line);
    }

    return lines;
  }

  bool contains(const std::string& text,
                const std::string& part)
  {
    return text.find(part) != std::string::npos;
  }

  void checkShaderConstant()
  {
    const auto lines = readLines(std::filesystem::path(VKE_RAY_TRACING_SHADERS) / "RayRecursion.glsl");
    check(!lines.empty(), "RayRecursion.glsl is readable");

    const std::string declaration = "const int rayRecursionDepth = ";
    int value = -1;

    for (const auto& line : lines)
    {
      if (line.rfind(declaration, 0) == 0)
      {
        value = std::atoi(line.c_str() + declaration.size());
      }
    }

    check(value == static_cast<int>(vke::rayRecursionDepth), "the shader limit equals the pipeline's");
  }

  void checkGuard()
  {
    check(vke::canTraceFrom(0), "the ray generation shader can trace");
    check(vke::canTraceFrom(1), "a primary hit can trace");
    check(vke::canTraceFrom(static_cast<int>(vke::rayRecursionDepth) - 1), "a hit one level above the limit can trace");
    check(!vke::canTraceFrom(static_cast<int>(vke::rayRecursionDepth)), "a hit at the limit traces nothing");
    check(!vke::canTraceFrom(static_cast<int>(vke::rayRecursionDepth) + 1), "a hit beyond the limit traces nothing");

    for (int depth = 0; depth < 100; depth++)
    {
      if (vke::canTraceFrom(depth))
      {
        check(static_cast<uint32_t>(depth + 1) <= vke::rayRecursionDepth, "a traced ray runs within the limit");
      }
    }
  }

  void checkDeviceLimit()
  {
    check(!vke::supportsRayRecursion(1), "a device with the spec minimum depth cannot ray trace");
    check(!vke::supportsRayRecursion(vke::rayRecursionDepth - 1), "a device one level short cannot ray trace");
    check(vke::supportsRayRecursion(vke::rayRecursionDepth), "a device with exactly the depth can ray trace");
    check(vke::supportsRayRecursion(31), "a device with more depth can ray trace");
  }

  // Every traceRayEXT and ray query (rayQueryInitializeEXT) outside the ray generation shader has a canTraceFrom check
  // just above it, in the same function or its caller's condition, and no shader keeps a limit of its own.
  void checkShaderGuards()
  {
    int traces = 0;

    for (const auto& entry : std::filesystem::directory_iterator(VKE_RAY_TRACING_SHADERS))
    {
      const auto path = entry.path();
      const auto extension = path.extension().string();

      if (extension == ".rgen" || extension == ".glsl")
      {
        continue;
      }

      const auto lines = readLines(path);
      const std::string name = path.filename().string();
      bool traced = false;
      bool includes = false;
      bool ownLimit = false;

      for (size_t i = 0; i < lines.size(); i++)
      {
        ownLimit = ownLimit || contains(lines[i], "MAX_DEPTH");
        includes = includes || contains(lines[i], "#include \"RayRecursion.glsl\"");

        if (!contains(lines[i], "traceRayEXT(") && !contains(lines[i], "rayQueryInitializeEXT("))
        {
          continue;
        }

        traced = true;
        ++traces;

        bool guarded = false;
        for (size_t j = i >= 24 ? i - 24 : 0; j < i; j++)
        {
          guarded = guarded || contains(lines[j], "canTraceFrom(");
        }

        check(guarded, name + " line " + std::to_string(i + 1) + ": the ray is guarded by canTraceFrom");
      }

      check(!ownLimit, name + " keeps no limit of its own");
      check(!traced || includes, name + " includes RayRecursion.glsl");
    }

    check(traces >= 7, "the scan found the trace call sites");
  }

} // namespace

int main()
{
  checkShaderConstant();
  checkGuard();
  checkDeviceLimit();
  checkShaderGuards();

  std::cout << g_checks - g_failures << '/' << g_checks << " ray recursion checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
