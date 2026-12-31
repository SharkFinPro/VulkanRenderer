#include "Allocations.h"
#include <cstddef>
#include <cstdlib>
#include <new>

namespace {

  int g_failAfter = -1;

} // namespace

void failAllocation(const int after)
{
  g_failAfter = after;
}

// The other forms of new and delete go through these
void* operator new(const size_t size)
{
  if (g_failAfter >= 0 && g_failAfter-- == 0)
  {
    throw std::bad_alloc();
  }

  if (void* memory = std::malloc(size > 0 ? size : 1))
  {
    return memory;
  }

  throw std::bad_alloc();
}

void operator delete(void* memory) noexcept
{
  std::free(memory);
}

void operator delete(void* memory,
                     size_t) noexcept
{
  std::free(memory);
}
