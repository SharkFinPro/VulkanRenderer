#ifndef VKE_FRAMESTATISTICS_H
#define VKE_FRAMESTATISTICS_H

#include "components/assets/residency/ResidencyStatistics.h"
#include "components/logicalDevice/MemoryBudget.h"
#include "utilities/TimingSpans.h"
#include <cstdint>
#include <vector>

namespace vke {

  // Commands the engine recorded into its own command buffers. ImGui's draws are not included.
  struct CommandCounts {
    uint32_t drawCalls = 0;
    uint64_t instances = 0;
    // By the bound pipeline's topology (trianglesPerInstance); points and lines add none.
    uint64_t triangles = 0;
    uint32_t dispatches = 0;
    uint32_t traceRays = 0;

    CommandCounts& operator+=(const CommandCounts& other)
    {
      drawCalls += other.drawCalls;
      instances += other.instances;
      triangles += other.triangles;
      dispatches += other.dispatches;
      traceRays += other.traceRays;
      return *this;
    }
  };

  // Engine objects that own GPU resources and have not been released (or shut down) yet.
  struct ResidentCounts {
    uint32_t textures = 0;
    uint32_t models = 0;
    uint32_t meshes = 0;
    uint32_t renderObjects = 0;
    uint32_t materials = 0;
    uint32_t lights = 0;
    uint32_t volumeSurfaces = 0;
  };

  // What one frame cost, read through Profiler::getFrameStatistics. Every field describes the same frame, frameNumber,
  // which is published once the GPU has finished it: a few frames after it was rendered. See
  // docs/architecture/profiling.md.
  struct FrameStatistics {
    // Counts calls to VulkanEngine::render() from 1; 0 until the first frame is published.
    uint64_t frameNumber = 0;

    struct Cpu {
      // From the start of this frame's render() to the start of the next one, the application's own work included.
      double frameMilliseconds = 0.0;
      // The part of the frame spent blocked: on the frame rate cap, on the GPU freeing a frame slot, on the swapchain.
      double waitMilliseconds = 0.0;
      // The engine's stages in render(), then "Application" for the time until the next render(), which holds the
      // application's own spans (CpuProfileScope).
      std::vector<TimingSpan> spans;

      [[nodiscard]] double workMilliseconds() const
      {
        return frameMilliseconds - waitMilliseconds;
      }
    } cpu;

    struct Gpu {
      // False when the device cannot time GPU work (no timestamp queries on its graphics and compute queues, or no
      // host query reset); the rest of Gpu is then empty.
      bool available = false;
      // Time the GPU spent on the frame: the time covered by its top-level spans (each a command buffer's work, on
      // any queue), counting overlap once.
      double frameMilliseconds = 0.0;
      // Per command buffer, then per pass. Starts are from the frame's earliest timestamp.
      std::vector<TimingSpan> spans;
    } gpu;

    CommandCounts commands;

    // At the end of the frame's render().
    ResidentCounts resources;

    // Mesh and texture data waiting to be copied to the GPU (EngineConfig::Rendering::uploadBytesPerFrame), at the end
    // of render().
    uint64_t pendingUploadBytes = 0;

    // Which textures and models gained and lost levels
    ResidencyStatistics residency;

    // Device memory of this process, at the end of the frame's render().
    struct Memory {
      // VK_EXT_memory_budget is supported; without it usage is 0 and the budgets are the heap sizes.
      bool budgetAvailable = false;
      uint64_t deviceLocalUsageBytes = 0;
      uint64_t deviceLocalBudgetBytes = 0;
      // Heaps that are not device-local (system memory on a discrete GPU).
      uint64_t hostUsageBytes = 0;
      uint64_t hostBudgetBytes = 0;
      // The engine's own device memory, not ImGui's or the driver's: the bytes its resources hold, the bytes of the
      // allocations they are parts of, how many allocations that is and the most the device allows
      // (maxMemoryAllocationCount).
      uint64_t engineUsedBytes = 0;
      uint64_t engineReservedBytes = 0;
      // The part of engineReservedBytes in device-local heaps.
      uint64_t engineDeviceLocalBytes = 0;
      uint32_t allocationCount = 0;
      uint32_t maxAllocationCount = 0;
      // The texels of the mip levels the 2D textures hold, and what they would be with every level resident. The
      // images a change is still filling, those it replaced until the GPU is done with them, and what the driver adds to
      // an image are not in it. A texture that is still to be compressed counts with what it takes uncompressed.
      uint64_t textureResidentBytes = 0;
      uint64_t textureFullBytes = 0;
      // The part of textureResidentBytes that is compressed (EngineConfig::Assets::textureCompression)
      uint64_t textureCompressedBytes = 0;
      // The same of the models: the vertices, indices and acceleration structures of the levels of detail they hold, and
      // about what they would be with every level. The difference is what the memory budget withholds.
      uint64_t geometryResidentBytes = 0;
      uint64_t geometryFullBytes = 0;
      // The part of engineReservedBytes that is free, but only for the images of 2D textures and the geometry of models.
      uint64_t textureSpareBytes = 0;
      // The device-local memory the engine keeps to (EngineConfig::Memory), and how close deviceLocalUsageBytes, or
      // engineDeviceLocalBytes without VK_EXT_memory_budget, is to it.
      uint64_t effectiveBudgetBytes = 0;
      MemoryPressure pressure = MemoryPressure::comfortable;
    } memory;
  };

} // namespace vke

#endif //VKE_FRAMESTATISTICS_H
