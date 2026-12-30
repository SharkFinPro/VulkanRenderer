#include "UploadRequest.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "utilities/Buffers.h"
#include <cstddef>
#include <cstring>
#include <utility>

namespace vke {

  void UploadRequest::write(const vk::DeviceSize offset,
                            const void* data,
                            const vk::DeviceSize size) const
  {
    std::memcpy(static_cast<std::byte*>(mapped) + offset, data, size);
  }

  vk::BufferImageCopy UploadRequest::writeRows(const MipRows& rows,
                                               const unsigned char* texels,
                                               const vk::ImageSubresourceLayers& subresource) const
  {
    write(rows.offset, texels + rows.firstRow * (rows.bytes / rows.rowCount), rows.bytes);

    return {
      .bufferOffset = rows.offset,
      .imageSubresource = subresource,
      .imageOffset = { 0, static_cast<int32_t>(rows.firstRow), 0 },
      .imageExtent = { rows.width, rows.rowCount, 1 }
    };
  }

  bool UploadRequest::hasWork() const
  {
    return !copies.empty() || image || blas || compaction;
  }

  void UploadRequest::drop()
  {
    copies.clear();
    image.reset();
    blas.reset();
    compaction.reset();
  }

  UploadRequest createUploadRequest(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                    std::weak_ptr<UploadState> owner,
                                    const vk::DeviceSize stagingSize,
                                    const MemoryRecovery recovery)
  {
    UploadRequest request;
    request.stagingSize = stagingSize;
    request.owner = std::move(owner);

    if (stagingSize == 0)
    {
      return request;
    }

    Buffers::createBuffer(
      logicalDevice,
      stagingSize,
      vk::BufferUsageFlagBits::eTransferSrc,
      vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
      request.stagingBuffer,
      request.stagingMemory,
      recovery
    );

    request.mapped = request.stagingMemory.map();

    return request;
  }

} // namespace vke
