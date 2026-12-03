// Headless checks of texture3DByteCount, which sizes the RGBA8 volume that Texture3D reads and uploads. No engine,
// no GPU: ctest runs this.
#include "source/components/assets/textures/Texture3DSize.h"
#include <iostream>

namespace {

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const char* name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

}

int main()
{
  using vke::texture3DByteCount;

  check(texture3DByteCount(2, 3, 4) == 96u, "small volume is 4 bytes per texel");
  check(texture3DByteCount(1, 1, 1) == 4u, "one texel");

  // 1024^3 * 4 = 2^32: wraps to 0 in 32-bit arithmetic
  check(texture3DByteCount(1024, 1024, 1024) == (size_t{ 1 } << 32), "product past 32 bits is exact");
  check(texture3DByteCount(2048, 2048, 2048) == (size_t{ 1 } << 35), "int product would overflow, size_t does not");

  check(!texture3DByteCount(0, 4, 4), "zero width rejected");
  check(!texture3DByteCount(4, -1, 4), "negative height rejected");
  check(!texture3DByteCount(4, 4, -2147483647 - 1), "INT_MIN depth rejected");

  if constexpr (sizeof(size_t) == 4)
  {
    check(!texture3DByteCount(2147483647, 2147483647, 2147483647), "size_t overflow rejected");
  }
  else
  {
    check(texture3DByteCount(2147483647, 2147483647, 2147483647).has_value() ==
          (sizeof(size_t) > 8), "huge volume is rejected only if it overflows size_t");
  }

  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
