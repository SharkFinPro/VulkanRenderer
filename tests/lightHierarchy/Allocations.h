#ifndef VKE_TEST_ALLOCATIONS_H
#define VKE_TEST_ALLOCATIONS_H

#include <cstddef>

// The calls of operator new so far in this program, which Allocations.cpp replaces to count them
[[nodiscard]] size_t allocationCount();

#endif //VKE_TEST_ALLOCATIONS_H
