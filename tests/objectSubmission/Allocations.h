#ifndef VKE_TEST_ALLOCATIONS_H
#define VKE_TEST_ALLOCATIONS_H

// Makes operator new, which Allocations.cpp replaces, throw std::bad_alloc once, after this many more calls; never when
// negative
void failAllocation(int after);

#endif //VKE_TEST_ALLOCATIONS_H
