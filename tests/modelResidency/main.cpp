// Checks how the levels of detail of models come and go, without a GPU: their place in the buffers, where they are read
// from, which of them draws ask for, and how models share the memory budget with textures
#include "Check.h"
#include <cmath>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <numbers>

namespace {

  int g_checks = 0;
  int g_failures = 0;

} // namespace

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

Grid makeGrid(const uint32_t side)
{
  Grid grid;

  for (uint32_t z = 0; z <= side; ++z)
  {
    for (uint32_t x = 0; x <= side; ++x)
    {
      const float u = static_cast<float>(x) / static_cast<float>(side);
      const float v = static_cast<float>(z) / static_cast<float>(side);
      const float turn = 2.0f * std::numbers::pi_v<float>;

      grid.vertices.push_back({
        .pos = { u, 0.05f * std::sin(u * turn) * std::cos(v * turn), v },
        .normal = { 0.0f, 1.0f, 0.0f },
        .texCoord = { u, v }
      });

      if (x < side && z < side)
      {
        const uint32_t at = z * (side + 1) + x;
        grid.indices.insert(grid.indices.end(), { at, at + side + 1, at + 1, at + 1, at + side + 1, at + side + 2 });
      }
    }
  }

  grid.vertices.push_back({ .pos = { 0.5f, 3.0f, 0.5f } });

  return grid;
}

int main()
{
  try
  {
    checkLayout();
    checkDemand();
    checkSources();
    checkStreaming();
    checkPolicy();
  }
  catch (const std::exception& e)
  {
    check(false, std::string("no exception, but: ") + e.what());
  }

  if (g_failures > 0)
  {
    std::cout << g_failures << " of " << g_checks << " checks failed\n";
    return EXIT_FAILURE;
  }

  std::cout << g_checks << " checks passed\n";
  return EXIT_SUCCESS;
}
