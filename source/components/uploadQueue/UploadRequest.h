#ifndef VKE_UPLOADREQUEST_H
#define VKE_UPLOADREQUEST_H

#include "components/logicalDevice/MemoryRecovery.h"
#include "components/logicalDevice/PooledMemory.h"
#include "utilities/UploadSchedule.h"
#include <vulkan/vulkan_raii.hpp>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace vke {

  class LogicalDevice;

  // Shared by an upload's owner (a Mesh, a Texture2D, or a Model for its levels) and the queue, which holds it
  // weakly: an owner that is gone by the time its request would be recorded has its request dropped, so the queue never
  // writes into destroyed resources.
  struct UploadState {
    bool ready = false;
    // Counted up as it becomes ready, for what has to hear of that without looking at every owner
    std::atomic<uint64_t>* readyCounter = nullptr;
  };

  struct UploadCopy {
    vk::Buffer destination;
    vk::DeviceSize sourceOffset = 0;
    vk::DeviceSize destinationOffset = 0;
    vk::DeviceSize size = 0;
  };

  // Levels a new image takes over from another one on the GPU: levelCount of them, the source's from sourceLevel on to
  // the new image's from destinationLevel on. The source is sampled before and after.
  struct UploadKeptMips {
    vk::Image source;
    uint32_t sourceLevel = 0;
    uint32_t destinationLevel = 0;
    uint32_t levelCount = 0;
  };

  // The part of a color image a request writes. All requests of one image are parts of one upload: the first one
  // discards what the image held, and the one that completes the upload leaves all of it ready to be sampled.
  struct UploadImage {
    vk::Image destination;
    // Level 0's
    vk::Extent2D extent;
    uint32_t mipLevels = 1;
    bool first = false;
    // Only with the first part, whose copies write other levels
    std::optional<UploadKeptMips> kept;
    // Out of the staging buffer. Offsets are multiples of the size of a texel, or of a block of
    // them in a compressed format.
    std::vector<vk::BufferImageCopy> copies;
  };

  // One bottom-level build, recorded after the copies of its request. The scratch buffer is allocated at enqueue time.
  struct UploadBlasBuild {
    vk::DeviceAddress vertexAddress = 0;
    vk::DeviceSize vertexStride = 0;
    uint32_t maxVertex = 0;
    vk::DeviceAddress indexAddress = 0;
    uint32_t primitiveCount = 0;
    vk::AccelerationStructureKHR destination;
    PooledMemory scratchMemory;
    vk::raii::Buffer scratchBuffer = nullptr;
    vk::DeviceAddress scratchAddress = 0;
    // Has the build allow compaction, and its compacted size written to the pool's only query after it. Null for one
    // that stays as it is built.
    vk::QueryPool compactedSizeQuery;
  };

  // Copies a bottom-level acceleration structure that allows compaction, built in an earlier frame, to a smaller one
  struct UploadBlasCompaction {
    vk::AccelerationStructureKHR source;
    vk::AccelerationStructureKHR destination;
  };

  // The most an upload that is waited for stages at once. A larger staging buffer would get device memory of its own
  // (needsDedicatedMemory), which takes longer to allocate than what it holds takes to copy.
  inline constexpr vk::DeviceSize s_waitedPartBytes = 32ull * 1024 * 1024;

  struct UploadRequest {
    PooledMemory stagingMemory;
    vk::raii::Buffer stagingBuffer = nullptr;
    // The staging memory stays mapped for the life of the request; fill it with write().
    void* mapped = nullptr;
    vk::DeviceSize stagingSize = 0;
    std::vector<UploadCopy> copies;
    std::optional<UploadImage> image;
    std::optional<UploadBlasBuild> blas;
    std::optional<UploadBlasCompaction> compaction;
    std::weak_ptr<UploadState> owner;
    // Whether the owner is ready once this was recorded: not for a part of an upload with more to come. Requests are
    // recorded in the order they were enqueued, so the last part's copies are never ahead of the others.
    bool completes = true;

    void write(vk::DeviceSize offset,
               const void* data,
               vk::DeviceSize size) const;

    // Writes rows of the mip level that starts at texels, and returns the copy that takes them to subresource, that
    // level in the image.
    [[nodiscard]] vk::BufferImageCopy writeRows(const MipRows& rows,
                                                const unsigned char* texels,
                                                const vk::ImageSubresourceLayers& subresource) const;

    // Whether there is anything to record, and so anything the GPU reads
    [[nodiscard]] bool hasWork() const;

    // Leaves nothing to record
    void drop();
  };

  // Allocates the staging buffer, none for a size of 0. recovery is MemoryRecovery::none for an upload the caller can do
  // without.
  [[nodiscard]] UploadRequest createUploadRequest(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                                  std::weak_ptr<UploadState> owner,
                                                  vk::DeviceSize stagingSize,
                                                  MemoryRecovery recovery);

} // namespace vke

#endif //VKE_UPLOADREQUEST_H
