#include "Allocations.h"
#include <atomic>
#include <cstdlib>
#include <new>

namespace {
  std::atomic<size_t> g_allocations = 0;
}

size_t allocationCount()
{
  return g_allocations;
}

// The other forms of new and delete go through these
void* operator new(const size_t size)
{
  ++g_allocations;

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
