#ifndef VKE_TESTS_MODELFILECHECK_H
#define VKE_TESTS_MODELFILECHECK_H

#include <source/VulkanEngine.h>

// Fails unless a model loaded from a ModelFile is the one loaded from the file's path, loadModel refuses a hand-built
// file of bad geometry, and a render object's matrix and submissions are what its setters and calls say
[[nodiscard]] bool checkModelFiles(vke::VulkanEngine& renderer);

#endif //VKE_TESTS_MODELFILECHECK_H
