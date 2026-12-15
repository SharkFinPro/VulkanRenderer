// Headless check of dispatchGroupCount, which sizes every compute dispatch. No engine, no GPU: ctest runs this.
#include "source/utilities/ComputeDispatch.h"
#include <array>
#include <cstdint>
#include <iostream>

namespace {

  int g_failures = 0;

  struct Case {
    uint32_t items;
    uint32_t groupSize;
    uint32_t groups;
  };

  constexpr std::array<Case, 11> CASES { {
    { 0, 256, 0 },
    { 1, 256, 1 },
    { 255, 256, 1 },
    { 256, 256, 1 },
    { 257, 256, 2 },
    { 5'000'000, 256, 19532 },
    { 8192, 256, 32 },
    { UINT32_MAX, 256, 16777216 },
    { 12345, 1, 12345 },
    { 0, 1, 0 },
    { UINT32_MAX, 1, UINT32_MAX }
  } };

  void fail(const char* what,
            const Case& c,
            const uint32_t got)
  {
    ++g_failures;
    std::cout << "FAIL: " << what << " items=" << c.items << " group=" << c.groupSize << " got=" << got << '\n';
  }

  void checkTable()
  {
    for (const Case& c : CASES)
    {
      const uint32_t got = vke::dispatchGroupCount(c.items, c.groupSize);

      if (got != c.groups)
      {
        fail("table", c, got);
      }
    }
  }

  // The groups cover every item, and one fewer would not.
  void checkCoverage(const uint32_t items,
                     const uint32_t groupSize)
  {
    const Case c { items, groupSize, 0 };
    const uint32_t groups = vke::dispatchGroupCount(items, groupSize);
    const uint64_t covered = static_cast<uint64_t>(groups) * groupSize;

    if (covered < items)
    {
      fail("under-covered", c, groups);
    }

    if (groups > 0 && covered - groupSize >= items)
    {
      fail("over-allocated", c, groups);
    }
  }

  void checkRange()
  {
    for (const uint32_t groupSize : { 1U, 2U, 64U, 256U, 1024U })
    {
      for (uint32_t items = 0; items < 5000; ++items)
      {
        checkCoverage(items, groupSize);
      }

      checkCoverage(UINT32_MAX, groupSize);
      checkCoverage(UINT32_MAX - 1, groupSize);
    }
  }

} // namespace

int main()
{
  checkTable();
  checkRange();

  if (g_failures != 0)
  {
    std::cout << g_failures << " failure(s)\n";
    return 1;
  }

  std::cout << "computeDispatch: all checks passed\n";
  return 0;
}
