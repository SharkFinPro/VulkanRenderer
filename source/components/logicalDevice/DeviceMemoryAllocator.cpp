#include "DeviceMemoryAllocator.h"
#include <algorithm>
#include <cassert>
#include <utility>

namespace vke {

  namespace {

    // Empty blocks kept for reuse, together and at most one of each kind
    constexpr uint64_t s_maxIdleBytes = 256ull * 1024 * 1024;

    // The most that any use of a buffer device address needs: acceleration structure scratch data takes up to 256
    // (minAccelerationStructureScratchOffsetAlignment), shader binding tables up to 64 and instances 16. Buffer memory
    // requirements do not include these.
    constexpr vk::DeviceSize s_deviceAddressAlignment = 256;

    [[nodiscard]] vk::MemoryAllocateFlagsInfo allocateFlags(const bool deviceAddress)
    {
      return {
        .flags = deviceAddress ? vk::MemoryAllocateFlagBits::eDeviceAddress : vk::MemoryAllocateFlags{}
      };
    }

  } // namespace

  bool isOutOfMemory(const vk::SystemError& error)
  {
    const auto result = static_cast<vk::Result>(error.code().value());

    return result == vk::Result::eErrorOutOfDeviceMemory || result == vk::Result::eErrorOutOfHostMemory ||
           result == vk::Result::eErrorTooManyObjects;
  }

  DeviceMemoryAllocator::DeviceMemoryAllocator(const vk::raii::Device& device,
                                               const vk::PhysicalDeviceMemoryProperties& memoryProperties,
                                               const vk::DeviceSize maxAllocationSize,
                                               const uint32_t maxAllocationCount)
    : m_device(device),
      m_memoryProperties(memoryProperties),
      m_maxAllocationSize(maxAllocationSize),
      m_statistics { .maxAllocationCount = maxAllocationCount }
  {
  }

  PooledMemory DeviceMemoryAllocator::allocate(const MemoryRequest& request)
  {
    MemoryRequest aligned = request;

    if (aligned.deviceAddress)
    {
      aligned.alignment = std::max(aligned.alignment, s_deviceAddressAlignment);
    }

    if (aligned.dedicatedImage || needsDedicatedMemory(aligned.size, maxBlockSize(aligned.memoryType)))
    {
      return allocateDedicated(aligned);
    }

    const MemoryBlockKind kind {
      .memoryType = aligned.memoryType,
      .deviceAddress = aligned.deviceAddress,
      .linear = aligned.linear,
      .imageGroup = aligned.imageGroup
    };

    if (PooledMemory memory = allocateFromBlocks(kind, aligned); memory.getSize() > 0)
    {
      return memory;
    }

    return allocateFromNewBlock(kind, aligned);
  }

  void DeviceMemoryAllocator::free(DeviceMemoryBlock& block,
                                   const vk::DeviceSize offset) noexcept
  {
    // Freed after the lock is released
    std::unique_ptr<DeviceMemoryBlock> discarded;

    const std::lock_guard lock(m_mutex);

    try
    {
      const uint64_t freed = block.ranges.free(offset);

      m_statistics.usedBytes -= freed;
      countSpare(block, static_cast<int64_t>(freed));
    }
    catch (...)
    {
      // Out of host memory: the range, and any free neighbors it was joining, stay out of use
      return;
    }

    if (block.dedicated)
    {
      discarded = removeBlock(m_dedicatedBlocks, block);
    }
    else if (block.ranges.isEmpty())
    {
      discarded = keepOrRemove(block);
    }
  }

  void* DeviceMemoryAllocator::map(DeviceMemoryBlock& block)
  {
    const std::lock_guard lock(m_mutex);

    if (!block.mapped)
    {
      block.mapped = block.memory.mapMemory(0, vk::WholeSize);
    }

    return block.mapped;
  }

  uint64_t DeviceMemoryAllocator::trim()
  {
    // Freed after the lock is released
    Blocks discarded;

    const std::lock_guard lock(m_mutex);
    const uint64_t before = m_statistics.reservedBytes;

    for (auto& [kind, blocks] : m_sharedBlocks)
    {
      for (auto block = blocks.begin(); block != blocks.end();)
      {
        if (!(*block)->ranges.isEmpty())
        {
          ++block;
          continue;
        }

        m_idleBytes -= (*block)->ranges.getSize();
        uncountBlock(**block);

        discarded.push_back(std::move(*block));
        block = blocks.erase(block);
      }
    }

    return before - m_statistics.reservedBytes;
  }

  void DeviceMemoryAllocator::shutdown()
  {
    trim();

    const std::lock_guard lock(m_mutex);

    assert(m_statistics.usedBytes == 0 && "device memory is still in use at shutdown");

    // A block with a range still out stays, without its memory, so that returning the range later is harmless
    for (auto& [kind, blocks] : m_sharedBlocks)
    {
      for (const auto& block : blocks)
      {
        block->memory = nullptr;
      }
    }

    for (const auto& block : m_dedicatedBlocks)
    {
      block->memory = nullptr;
    }
  }

  MemoryStatistics DeviceMemoryAllocator::getStatistics() const
  {
    const std::lock_guard lock(m_mutex);

    return m_statistics;
  }

  uint64_t DeviceMemoryAllocator::maxBlockSize(const uint32_t memoryType) const
  {
    const uint32_t heap = m_memoryProperties.memoryTypes[memoryType].heapIndex;

    return maxMemoryBlockSize(m_memoryProperties.memoryHeaps[heap].size, m_maxAllocationSize);
  }

  PooledMemory DeviceMemoryAllocator::allocateDedicated(const MemoryRequest& request)
  {
    const vk::MemoryDedicatedAllocateInfo dedicatedInfo {
      .image = request.dedicatedImage
    };

    vk::MemoryAllocateFlagsInfo flagsInfo = allocateFlags(request.deviceAddress);
    flagsInfo.pNext = request.dedicatedImage ? &dedicatedInfo : nullptr;

    auto block = std::make_unique<DeviceMemoryBlock>(DeviceMemoryBlock {
      .memory = allocateDeviceMemory({
        .pNext = &flagsInfo,
        .allocationSize = request.size,
        .memoryTypeIndex = request.memoryType
      }),
      .ranges = MemorySuballocator(request.size),
      .kind = {
        .memoryType = request.memoryType,
        .deviceAddress = request.deviceAddress,
        .linear = request.linear
      },
      .dedicated = true
    });

    const std::lock_guard lock(m_mutex);

    return takeFromNew(m_dedicatedBlocks, std::move(block), request);
  }

  PooledMemory DeviceMemoryAllocator::allocateFromBlocks(const MemoryBlockKind& kind,
                                                         const MemoryRequest& request)
  {
    const std::lock_guard lock(m_mutex);

    const Blocks& blocks = m_sharedBlocks[kind];

    // Blocks in use first, so that an empty one stays free to be released
    for (const bool empty : { false, true })
    {
      for (const auto& block : blocks)
      {
        if (block->ranges.isEmpty() != empty)
        {
          continue;
        }

        if (PooledMemory memory = takeRange(*block, request); memory.getSize() > 0)
        {
          if (empty)
          {
            m_idleBytes -= block->ranges.getSize();
          }

          return memory;
        }
      }
    }

    return {};
  }

  PooledMemory DeviceMemoryAllocator::allocateFromNewBlock(const MemoryBlockKind& kind,
                                                           const MemoryRequest& request)
  {
    size_t blockCount = 0;

    {
      const std::lock_guard lock(m_mutex);

      blockCount = m_sharedBlocks[kind].size();
    }

    const uint64_t most = maxBlockSize(kind.memoryType);

    auto block = createBlock(kind, isStreamedMemoryGroup(kind.imageGroup)
                                     ? newStreamedBlockSize(blockCount, request.size, most)
                                     : newMemoryBlockSize(blockCount, request.size, most), request.size);

    const std::lock_guard lock(m_mutex);

    return takeFromNew(m_sharedBlocks[kind], std::move(block), request);
  }

  std::unique_ptr<DeviceMemoryBlock> DeviceMemoryAllocator::createBlock(const MemoryBlockKind& kind,
                                                                        uint64_t blockSize,
                                                                        const uint64_t size)
  {
    const vk::MemoryAllocateFlagsInfo flagsInfo = allocateFlags(kind.deviceAddress);

    while (true)
    {
      try
      {
        return std::make_unique<DeviceMemoryBlock>(DeviceMemoryBlock {
          .memory = allocateDeviceMemory({
            .pNext = &flagsInfo,
            .allocationSize = blockSize,
            .memoryTypeIndex = kind.memoryType
          }),
          .ranges = MemorySuballocator(blockSize),
          .kind = kind
        });
      }
      catch (const vk::SystemError& error)
      {
        const auto smaller = smallerMemoryBlockSize(blockSize, size);

        if (!isOutOfMemory(error) || !smaller)
        {
          throw;
        }

        blockSize = *smaller;
      }
    }
  }

  vk::raii::DeviceMemory DeviceMemoryAllocator::allocateDeviceMemory(const vk::MemoryAllocateInfo& allocateInfo)
  {
    try
    {
      return m_device.allocateMemory(allocateInfo);
    }
    catch (const vk::SystemError& error)
    {
      if (!isOutOfMemory(error))
      {
        throw;
      }
    }

    trim();

    return m_device.allocateMemory(allocateInfo);
  }

  PooledMemory DeviceMemoryAllocator::takeRange(DeviceMemoryBlock& block,
                                                const MemoryRequest& request)
  {
    const auto offset = block.ranges.allocate(request.size, request.alignment);

    if (!offset)
    {
      return {};
    }

    m_statistics.usedBytes += request.size;
    countSpare(block, -static_cast<int64_t>(request.size));

    return { *this, block, *offset, request.size };
  }

  PooledMemory DeviceMemoryAllocator::takeFromNew(Blocks& blocks,
                                                  std::unique_ptr<DeviceMemoryBlock> block,
                                                  const MemoryRequest& request)
  {
    DeviceMemoryBlock& added = addBlock(blocks, std::move(block));

    try
    {
      return takeRange(added, request);
    }
    catch (...)
    {
      static_cast<void>(removeBlock(blocks, added));
      throw;
    }
  }

  DeviceMemoryBlock& DeviceMemoryAllocator::addBlock(Blocks& blocks,
                                                     std::unique_ptr<DeviceMemoryBlock> block)
  {
    const uint64_t size = block->ranges.getSize();
    const bool deviceLocal = isDeviceLocal(block->kind.memoryType);

    blocks.push_back(std::move(block));

    m_statistics.reservedBytes += size;
    m_statistics.deviceLocalReservedBytes += deviceLocal ? size : 0;
    m_statistics.allocationCount++;

    countSpare(*blocks.back(), static_cast<int64_t>(size));

    return *blocks.back();
  }

  std::unique_ptr<DeviceMemoryBlock> DeviceMemoryAllocator::removeBlock(Blocks& blocks,
                                                                        const DeviceMemoryBlock& block) noexcept
  {
    const auto found = std::ranges::find_if(blocks, [&block](const auto& owned) { return owned.get() == &block; });

    if (found == blocks.end())
    {
      return nullptr;
    }

    auto removed = std::move(*found);
    blocks.erase(found);

    uncountBlock(*removed);

    return removed;
  }

  void DeviceMemoryAllocator::uncountBlock(const DeviceMemoryBlock& block) noexcept
  {
    const uint64_t size = block.ranges.getSize();

    m_statistics.reservedBytes -= size;
    m_statistics.deviceLocalReservedBytes -= isDeviceLocal(block.kind.memoryType) ? size : 0;
    m_statistics.allocationCount--;
    countSpare(block, -static_cast<int64_t>(size));
  }

  void DeviceMemoryAllocator::countSpare(const DeviceMemoryBlock& block,
                                         const int64_t bytes) noexcept
  {
    // Of a dedicated block the kind does not say, and nothing of it is spare
    if (!block.dedicated && isStreamedMemoryGroup(block.kind.imageGroup))
    {
      m_statistics.streamedSpareBytes += static_cast<uint64_t>(bytes);
    }
  }

  bool DeviceMemoryAllocator::isDeviceLocal(const uint32_t memoryType) const noexcept
  {
    const uint32_t heap = m_memoryProperties.memoryTypes[memoryType].heapIndex;

    return static_cast<bool>(m_memoryProperties.memoryHeaps[heap].flags & vk::MemoryHeapFlagBits::eDeviceLocal);
  }

  std::unique_ptr<DeviceMemoryBlock> DeviceMemoryAllocator::keepOrRemove(DeviceMemoryBlock& block) noexcept
  {
    const auto found = m_sharedBlocks.find(block.kind);

    if (found == m_sharedBlocks.end())
    {
      return nullptr;
    }

    const auto other = std::ranges::find_if(found->second, [&block](const auto& candidate) {
      return candidate.get() != &block && candidate->ranges.isEmpty();
    });

    const DeviceMemoryBlock* idle = other == found->second.end() ? nullptr : other->get();
    const uint64_t idleSize = idle ? idle->ranges.getSize() : 0;
    const uint64_t size = block.ranges.getSize();

    // The larger of two empty blocks stays, since it serves more requests
    if (idleSize >= size || m_idleBytes - idleSize + size > s_maxIdleBytes)
    {
      return removeBlock(found->second, block);
    }

    m_idleBytes = m_idleBytes - idleSize + size;

    return idle ? removeBlock(found->second, *idle) : nullptr;
  }

} // namespace vke
