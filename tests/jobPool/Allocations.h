#ifndef VKE_TEST_ALLOCATIONS_H
#define VKE_TEST_ALLOCATIONS_H

// Makes operator new, which Allocations.cpp replaces, throw std::bad_alloc on the calling thread after this many more
// calls, and from then on; never when negative
void failAllocations(int after);

#endif //VKE_TEST_ALLOCATIONS_H
