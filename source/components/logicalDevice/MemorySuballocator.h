#ifndef VKE_MEMORYSUBALLOCATOR_H
#define VKE_MEMORYSUBALLOCATOR_H

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace vke {

  // The byte ranges of one block of memory. Engine independent, so it is tested without a GPU.
  class MemorySuballocator {
  public:
    explicit MemorySuballocator(uint64_t size);

    // The offset of size free bytes at a multiple of alignment, from the smallest free range found that holds them.
    // Nothing when no range does, the size is 0 or the alignment is not a power of two. Alignment padding stays free.
    [[nodiscard]] std::optional<uint64_t> allocate(uint64_t size,
                                                   uint64_t alignment);

    // Frees the range allocate returned at offset, joining it with its free neighbors. Returns its size, or 0 when
    // nothing is allocated there.
    uint64_t free(uint64_t offset);

    [[nodiscard]] uint64_t getSize() const;

    [[nodiscard]] uint64_t getUsedBytes() const;

    [[nodiscard]] size_t getFreeRangeCount() const;

    [[nodiscard]] bool isEmpty() const;

  private:
    uint64_t m_size = 0;
    uint64_t m_usedBytes = 0;

    std::map<uint64_t, uint64_t> m_free; // Size by offset
    std::set<std::pair<uint64_t, uint64_t>> m_freeBySize; // Size, offset
    std::map<uint64_t, uint64_t> m_allocated; // Size by offset

    [[nodiscard]] std::set<std::pair<uint64_t, uint64_t>>::const_iterator findFit(uint64_t size,
                                                                                  uint64_t alignment) const;

    void insertFree(uint64_t offset,
                    uint64_t size);

    void eraseFree(std::map<uint64_t, uint64_t>::iterator range);
  };

  // Shared blocks start at this size and double with each block of their kind, up to the maximum
  inline constexpr uint64_t s_initialMemoryBlockBytes = 8ull * 1024 * 1024;
  inline constexpr uint64_t s_maxMemoryBlockBytes = 64ull * 1024 * 1024;

  // Those of streamed images and buffers are about this large at most, unless four of them are larger
  inline constexpr uint64_t s_maxStreamedBlockBytes = 16ull * 1024 * 1024;

  // Images below this share blocks even when the driver prefers otherwise, so that many textures do not reach the
  // device's allocation limit
  inline constexpr uint64_t s_minPreferredDedicatedBytes = 8ull * 1024 * 1024;

  // Larger images never share: only two or three would fit in a block, and one that stays keeps all of it
  inline constexpr uint64_t s_maxSharedImageBytes = 16ull * 1024 * 1024;

  // What becomes of an image, which says what it may share a block with
  enum class ImageLifetime : uint8_t {
    // The GPU writes it
    target,
    // It is loaded and stays as it is
    fixed,
    // It is replaced by a smaller or a larger one as memory allows (Texture2D)
    streamed
  };

  // Images share blocks only within their group: of one lifetime, and streamed ones of about one size. Anything else
  // among streamed ones would keep their blocks in use when they are replaced by smaller ones.
  [[nodiscard]] uint8_t imageMemoryGroup(uint64_t size,
                                         ImageLifetime lifetime);

  // The group of a streamed resource of so many bytes. Buffers have groups of the same numbers, whose blocks are others.
  [[nodiscard]] uint8_t streamedMemoryGroup(uint64_t size);

  // Whether the group is one of streamed images or buffers
  [[nodiscard]] bool isStreamedMemoryGroup(uint8_t group);

  // The largest shared block in a heap: at most an eighth of it, so that one block does not use up a small heap
  [[nodiscard]] uint64_t maxMemoryBlockSize(uint64_t heapSize,
                                            uint64_t maxAllocationSize);

  // Whether a request gets an allocation of its own rather than a part of a shared block
  [[nodiscard]] bool needsDedicatedMemory(uint64_t size,
                                          uint64_t maxBlockSize);

  // Whether an image gets an allocation of its own for its size or for what the driver reports about it
  // (VkMemoryDedicatedRequirements)
  [[nodiscard]] bool needsDedicatedImageMemory(uint64_t size,
                                               bool driverPrefers,
                                               bool driverRequires);

  // The size of the next shared block, for a request that does not need a dedicated allocation
  [[nodiscard]] uint64_t newMemoryBlockSize(size_t blockCount,
                                            uint64_t size,
                                            uint64_t maxBlockSize);

  // The same for streamed resources: a whole number of the request's size, as most textures are of few sizes, and small, so
  // that few have to go for a block to be given back
  [[nodiscard]] uint64_t newStreamedBlockSize(size_t blockCount,
                                              uint64_t size,
                                              uint64_t maxBlockSize);

  // What to try when a block of blockSize cannot be allocated: half of it, then the request's own size, then nothing
  [[nodiscard]] std::optional<uint64_t> smallerMemoryBlockSize(uint64_t blockSize,
                                                               uint64_t size);

} // namespace vke

#endif //VKE_MEMORYSUBALLOCATOR_H
