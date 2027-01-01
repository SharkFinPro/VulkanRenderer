#include "Allocations.h"
#include <cstddef>
#include <cstdlib>
#include <new>

namespace {

  thread_local int t_allocationsLeft = -1;

} // namespace

void failAllocations(const int after)
{
  t_allocationsLeft = after;
}

// The other forms of new and delete go through these
void* operator new(const size_t size)
{
  if (t_allocationsLeft == 0)
  {
    throw std::bad_alloc();
  }

  if (t_allocationsLeft > 0)
  {
    --t_allocationsLeft;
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
