#include "MemorySuballocator.h"
#include <algorithm>
#include <bit>
#include <iterator>
#include <limits>

namespace vke {

  namespace {

    // Ranges that hold the size but not at the alignment are looked at only this often, which keeps a search logarithmic
    constexpr int s_maxMisalignedRanges = 8;

    [[nodiscard]] uint64_t paddingTo(const uint64_t offset,
                                     const uint64_t alignment)
    {
      return (alignment - (offset & (alignment - 1))) & (alignment - 1);
    }

  } // namespace

  MemorySuballocator::MemorySuballocator(const uint64_t size)
    : m_size(size)
  {
    if (size > 0)
    {
      insertFree(0, size);
    }
  }

  std::optional<uint64_t> MemorySuballocator::allocate(const uint64_t size,
                                                       const uint64_t alignment)
  {
    if (size == 0 || !std::has_single_bit(alignment))
    {
      return std::nullopt;
    }

    const auto found = findFit(size, alignment);

    if (found == m_freeBySize.end())
    {
      return std::nullopt;
    }

    const auto [rangeSize, rangeOffset] = *found;
    const uint64_t padding = paddingTo(rangeOffset, alignment);
    const uint64_t offset = rangeOffset + padding;
    const uint64_t tail = rangeSize - padding - size;

    m_allocated.emplace(offset, size);
    eraseFree(m_free.find(rangeOffset));

    if (padding > 0)
    {
      insertFree(rangeOffset, padding);
    }

    if (tail > 0)
    {
      insertFree(offset + size, tail);
    }

    m_usedBytes += size;

    return offset;
  }

  uint64_t MemorySuballocator::free(const uint64_t offset)
  {
    const auto allocated = m_allocated.find(offset);

    if (allocated == m_allocated.end())
    {
      return 0;
    }

    const uint64_t size = allocated->second;
    uint64_t begin = offset;
    uint64_t end = offset + size;

    auto next = m_free.lower_bound(offset);

    if (next != m_free.end() && next->first == end)
    {
      end += next->second;
      const auto merged = next++;
      eraseFree(merged);
    }

    if (next != m_free.begin())
    {
      if (const auto previous = std::prev(next); previous->first + previous->second == begin)
      {
        begin = previous->first;
        eraseFree(previous);
      }
    }

    insertFree(begin, end - begin);
    m_allocated.erase(allocated);
    m_usedBytes -= size;

    return size;
  }

  uint64_t MemorySuballocator::getSize() const
  {
    return m_size;
  }

  uint64_t MemorySuballocator::getUsedBytes() const
  {
    return m_usedBytes;
  }

  size_t MemorySuballocator::getFreeRangeCount() const
  {
    return m_free.size();
  }

  bool MemorySuballocator::isEmpty() const
  {
    return m_allocated.empty();
  }

  std::set<std::pair<uint64_t, uint64_t>>::const_iterator MemorySuballocator::findFit(const uint64_t size,
                                                                                      const uint64_t alignment) const
  {
    auto range = m_freeBySize.lower_bound({ size, 0 });

    for (int i = 0; i < s_maxMisalignedRanges && range != m_freeBySize.end(); ++i, ++range)
    {
      if (paddingTo(range->second, alignment) <= range->first - size)
      {
        return range;
      }
    }

    if (range == m_freeBySize.end() || alignment - 1 > std::numeric_limits<uint64_t>::max() - size)
    {
      return m_freeBySize.end();
    }

    // A range this large holds the size wherever it starts
    return m_freeBySize.lower_bound({ size + alignment - 1, 0 });
  }

  void MemorySuballocator::insertFree(const uint64_t offset,
                                      const uint64_t size)
  {
    m_free.emplace(offset, size);
    m_freeBySize.emplace(size, offset);
  }

  void MemorySuballocator::eraseFree(const std::map<uint64_t, uint64_t>::iterator range)
  {
    m_freeBySize.erase({ range->second, range->first });
    m_free.erase(range);
  }

  uint64_t maxMemoryBlockSize(const uint64_t heapSize,
                              const uint64_t maxAllocationSize)
  {
    return std::min({ s_maxMemoryBlockBytes, heapSize / 8, maxAllocationSize });
  }

  bool needsDedicatedMemory(const uint64_t size,
                            const uint64_t maxBlockSize)
  {
    return size > maxBlockSize / 2;
  }

  bool needsDedicatedImageMemory(const uint64_t size,
                                 const bool driverPrefers,
                                 const bool driverRequires)
  {
    return driverRequires || size > s_maxSharedImageBytes || (driverPrefers && size >= s_minPreferredDedicatedBytes);
  }

  uint8_t imageMemoryGroup(const uint64_t size,
                           const ImageLifetime lifetime)
  {
    if (lifetime != ImageLifetime::streamed)
    {
      return lifetime == ImageLifetime::target ? 0 : 1;
    }

    return streamedMemoryGroup(size);
  }

  uint8_t streamedMemoryGroup(const uint64_t size)
  {
    constexpr uint64_t mebibyte = 1024 * 1024;

    // With a full mip chain at four bytes a texel: up to 256 texels a side, 512, and 1024
    return size < mebibyte ? 2 : size < 4 * mebibyte ? 3 : 4;
  }

  bool isStreamedMemoryGroup(const uint8_t group)
  {
    return group >= streamedMemoryGroup(0);
  }

  uint64_t newMemoryBlockSize(const size_t blockCount,
                              const uint64_t size,
                              const uint64_t maxBlockSize)
  {
    uint64_t blockSize = std::min(s_initialMemoryBlockBytes, maxBlockSize);

    for (size_t i = 0; i < blockCount && blockSize < maxBlockSize; ++i)
    {
      blockSize = std::min(blockSize * 2, maxBlockSize);
    }

    while (blockSize < size && blockSize < maxBlockSize)
    {
      blockSize = std::min(blockSize * 2, maxBlockSize);
    }

    return std::max(blockSize, size);
  }

  uint64_t newStreamedBlockSize(const size_t blockCount,
                                const uint64_t size,
                                const uint64_t maxBlockSize)
  {
    const uint64_t about = newMemoryBlockSize(blockCount, size, std::min(maxBlockSize, s_maxStreamedBlockBytes));
    const uint64_t count = std::clamp<uint64_t>(about / size, 4, std::max<uint64_t>(maxBlockSize / size, 4));

    return std::min(count * size, std::max(maxBlockSize, size));
  }

  std::optional<uint64_t> smallerMemoryBlockSize(const uint64_t blockSize,
                                                 const uint64_t size)
  {
    if (blockSize <= size)
    {
      return std::nullopt;
    }

    return std::max(blockSize / 2, size);
  }

} // namespace vke
