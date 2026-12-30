#ifndef VKE_TESTS_MODELRESIDENCY_CHECK_H
#define VKE_TESTS_MODELRESIDENCY_CHECK_H

#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <cstdint>
#include <string>
#include <vector>

// Counts a check, and prints the name of one that fails
void check(bool condition,
           const std::string& name);

struct Grid {
  std::vector<vke::Vertex> vertices;
  std::vector<uint32_t> indices;
};

// Bumps of 2 * side * side triangles, with a last vertex that none of them uses
[[nodiscard]] Grid makeGrid(uint32_t side);

// What the buffers hold with some levels left out: ModelLevels.h
void checkLayout();

// Which level draws need and get: GeometryDemand.h
void checkDemand();

// Where the levels come from once the model let go of its geometry: ModelSource.h and PackedModelCache.h
void checkSources();

// How a change of the levels goes on, waits or gives way: ModelStreaming.h and PendingAssets.h
void checkStreaming();

// How models and textures share a budget, on a device that is only simulated: ResidencyPlanner.h
void checkPolicy();

#endif //VKE_TESTS_MODELRESIDENCY_CHECK_H
