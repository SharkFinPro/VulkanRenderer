#include <components/logicalDevice/MemorySuballocator.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <random>
#include <vector>

namespace {

  int s_failures = 0;

  void check(const bool condition,
             const char* what,
             const int line)
  {
    if (!condition)
    {
      std::cerr << "FAIL line " << line << ": " << what << std::endl;
      ++s_failures;
    }
  }

#define CHECK(condition) check((condition), #condition, __LINE__)

  constexpr uint64_t MiB = 1024 * 1024;

  void testAlignmentAndPadding()
  {
    vke::MemorySuballocator block(1024);

    CHECK(block.allocate(10, 1) == 0u);
    CHECK(block.allocate(100, 256) == 256u);
    CHECK(block.getUsedBytes() == 110);
    // The padding between them is still free, and is where a small request goes
    CHECK(block.getFreeRangeCount() == 2);
    CHECK(block.allocate(246, 2) == 10u);
    CHECK(block.getFreeRangeCount() == 1);

    CHECK(!block.allocate(0, 1));
    CHECK(!block.allocate(1, 0));
    CHECK(!block.allocate(1, 3));
    CHECK(!block.allocate(std::numeric_limits<uint64_t>::max(), 1));
    CHECK(!block.allocate(std::numeric_limits<uint64_t>::max(), 1ull << 63));
    CHECK(!block.allocate(2, 1ull << 63));
  }

  void testBestFit()
  {
    vke::MemorySuballocator block(1000);

    const auto first = block.allocate(300, 1);
    static_cast<void>(block.allocate(10, 1));
    const auto second = block.allocate(100, 1);
    static_cast<void>(block.allocate(10, 1));

    CHECK(block.free(*first) == 300);
    CHECK(block.free(*second) == 100);

    // The 100 byte hole, not the 300 byte one or the 580 byte tail
    CHECK(block.allocate(90, 1) == second);
    CHECK(block.allocate(200, 1) == first);
  }

  // A range of the right size that cannot hold the request at its alignment is passed over for one that can
  void testMisalignedRanges()
  {
    vke::MemorySuballocator block(8192);
    std::vector<uint64_t> holes;

    // Twenty 64 byte holes at odd multiples of 64, more than the allocator looks at one by one
    for (int i = 0; i < 20; ++i)
    {
      static_cast<void>(block.allocate(64, 1));
      holes.push_back(*block.allocate(64, 1));
    }

    for (const uint64_t hole : holes)
    {
      static_cast<void>(block.free(hole));
    }

    const auto offset = block.allocate(64, 128);
    CHECK(offset && *offset % 128 == 0);
  }

  void testCoalescing()
  {
    std::array<int, 4> order { 0, 1, 2, 3 };

    do
    {
      vke::MemorySuballocator block(400);
      std::array<uint64_t, 4> offsets {};

      for (auto& offset : offsets)
      {
        offset = *block.allocate(100, 4);
      }

      for (const int i : order)
      {
        CHECK(block.free(offsets[i]) == 100);
      }

      CHECK(block.isEmpty());
      CHECK(block.getFreeRangeCount() == 1);
      CHECK(block.getUsedBytes() == 0);
      CHECK(block.allocate(400, 4) == 0u);
    } while (std::ranges::next_permutation(order).found);
  }

  void testFullBlock()
  {
    vke::MemorySuballocator block(256);

    CHECK(block.allocate(256, 256) == 0u);
    CHECK(!block.allocate(1, 1));
    CHECK(block.free(1) == 0);
    CHECK(block.free(0) == 256);
    CHECK(block.free(0) == 0);
    CHECK(!block.allocate(257, 1));
    CHECK(block.allocate(256, 1) == 0u);
  }

  using Model = std::map<uint64_t, uint64_t>; // Size by offset

  // Whether some gap of the model holds size bytes at the alignment
  [[nodiscard]] bool hasRoom(const Model& model,
                             const uint64_t blockSize,
                             const uint64_t size,
                             const uint64_t alignment)
  {
    uint64_t begin = 0;

    const auto fits = [&](const uint64_t end) {
      const uint64_t aligned = (begin + alignment - 1) / alignment * alignment;
      return aligned <= end && size <= end - aligned;
    };

    for (const auto& [offset, taken] : model)
    {
      if (fits(offset))
      {
        return true;
      }

      begin = offset + taken;
    }

    return fits(blockSize);
  }

  [[nodiscard]] bool overlaps(const Model& model,
                              const uint64_t offset,
                              const uint64_t size)
  {
    const auto next = model.lower_bound(offset);

    if (next != model.end() && next->first < offset + size)
    {
      return true;
    }

    return next != model.begin() && std::prev(next)->first + std::prev(next)->second > offset;
  }

  // The free ranges a model implies: the gaps between its allocations
  [[nodiscard]] size_t gapCount(const Model& model,
                                const uint64_t blockSize)
  {
    size_t gaps = 0;
    uint64_t begin = 0;

    for (const auto& [offset, size] : model)
    {
      gaps += offset > begin ? 1 : 0;
      begin = offset + size;
    }

    return gaps + (blockSize > begin ? 1 : 0);
  }

  void testRandomized()
  {
    constexpr uint64_t blockSize = 64 * 1024;
    vke::MemorySuballocator block(blockSize);
    Model model;
    uint64_t used = 0;
    // The engine is deterministic for a seed, so a failure repeats
    std::mt19937_64 random(1234);

    for (int step = 0; step < 200000 && s_failures == 0; ++step)
    {
      if (model.empty() || random() % 5 < 3)
      {
        const uint64_t size = 1 + random() % 2000;
        const uint64_t alignment = 1ull << (random() % 10);
        const auto offset = block.allocate(size, alignment);

        if (!offset)
        {
          // Refusing is only right when there is no room, or the room is in a range too small to be sure of
          CHECK(!hasRoom(model, blockSize, size + alignment - 1, 1));
          continue;
        }

        CHECK(*offset % alignment == 0);
        CHECK(*offset + size <= blockSize);
        CHECK(!overlaps(model, *offset, size));

        model.emplace(*offset, size);
        used += size;
      }
      else
      {
        const auto victim = std::next(model.begin(), static_cast<std::ptrdiff_t>(random() % model.size()));

        CHECK(block.free(victim->first) == victim->second);

        used -= victim->second;
        model.erase(victim);
      }

      CHECK(block.getUsedBytes() == used);
      CHECK(block.getFreeRangeCount() == gapCount(model, blockSize));
      CHECK(block.isEmpty() == model.empty());
    }
  }

  void testBlockSizes()
  {
    constexpr uint64_t unlimited = std::numeric_limits<uint64_t>::max();

    CHECK(vke::maxMemoryBlockSize(8192 * MiB, unlimited) == 64 * MiB);
    // An eighth of a small heap, and never more than one allocation may hold
    CHECK(vke::maxMemoryBlockSize(256 * MiB, unlimited) == 32 * MiB);
    CHECK(vke::maxMemoryBlockSize(8192 * MiB, 16 * MiB) == 16 * MiB);

    CHECK(!vke::needsDedicatedMemory(32 * MiB, 64 * MiB));
    CHECK(vke::needsDedicatedMemory(32 * MiB + 1, 64 * MiB));
    CHECK(vke::needsDedicatedMemory(16 * MiB + 1, 32 * MiB));

    CHECK(!vke::needsDedicatedImageMemory(8 * MiB - 1, true, false));
    CHECK(vke::needsDedicatedImageMemory(8 * MiB, true, false));
    CHECK(vke::needsDedicatedImageMemory(1, false, true));
    CHECK(!vke::needsDedicatedImageMemory(8 * MiB, false, false));
    CHECK(!vke::needsDedicatedImageMemory(16 * MiB, false, false));
    CHECK(vke::needsDedicatedImageMemory(16 * MiB + 1, false, false));

    // Textures of 256, 512 and 1024 texels a side
    CHECK(vke::imageMemoryGroup(350'000, vke::ImageLifetime::streamed) == 2);
    CHECK(vke::imageMemoryGroup(1'400'000, vke::ImageLifetime::streamed) == 3);
    CHECK(vke::imageMemoryGroup(5'600'000, vke::ImageLifetime::streamed) == 4);
    // Whatever their size, others are not among them
    CHECK(vke::imageMemoryGroup(350'000, vke::ImageLifetime::target) == 0);
    CHECK(vke::imageMemoryGroup(5'600'000, vke::ImageLifetime::target) == 0);
    CHECK(vke::imageMemoryGroup(350'000, vke::ImageLifetime::fixed) == 1);
    CHECK(vke::imageMemoryGroup(5'600'000, vke::ImageLifetime::fixed) == 1);
    CHECK(vke::isStreamedMemoryGroup(2));
    CHECK(vke::isStreamedMemoryGroup(4));
    CHECK(!vke::isStreamedMemoryGroup(1));

  }

  void testNewBlockSizes()
  {
    CHECK(vke::newMemoryBlockSize(0, 100, 64 * MiB) == 8 * MiB);
    CHECK(vke::newMemoryBlockSize(1, 100, 64 * MiB) == 16 * MiB);
    CHECK(vke::newMemoryBlockSize(2, 100, 64 * MiB) == 32 * MiB);
    CHECK(vke::newMemoryBlockSize(3, 100, 64 * MiB) == 64 * MiB);
    CHECK(vke::newMemoryBlockSize(1000, 100, 64 * MiB) == 64 * MiB);
    CHECK(vke::newMemoryBlockSize(0, 20 * MiB, 64 * MiB) == 32 * MiB);
    CHECK(vke::newMemoryBlockSize(0, 100, 4 * MiB) == 4 * MiB);
    CHECK(vke::newMemoryBlockSize(5, 100, 4 * MiB) == 4 * MiB);

    // Without anything left over for textures of one size
    CHECK(vke::newStreamedBlockSize(0, MiB, 64 * MiB) == 8 * MiB);
    CHECK(vke::newStreamedBlockSize(1000, MiB, 64 * MiB) == 16 * MiB);
    CHECK(vke::newStreamedBlockSize(1000, 1'400'000, 64 * MiB) == 11 * 1'400'000);
    CHECK(vke::newStreamedBlockSize(0, 5'600'000, 64 * MiB) == 4 * 5'600'000);
    CHECK(vke::newStreamedBlockSize(1000, 5'600'000, 64 * MiB) == 4 * 5'600'000);
    CHECK(vke::newStreamedBlockSize(0, 16 * MiB, 64 * MiB) == 64 * MiB);
    CHECK(vke::newStreamedBlockSize(5, 2 * MiB, 4 * MiB) == 4 * MiB);

    CHECK(vke::smallerMemoryBlockSize(64 * MiB, 100) == 32 * MiB);
    CHECK(vke::smallerMemoryBlockSize(64 * MiB, 40 * MiB) == 40 * MiB);
    CHECK(!vke::smallerMemoryBlockSize(40 * MiB, 40 * MiB));
  }

} // namespace

int main()
{
  testAlignmentAndPadding();
  testBestFit();
  testMisalignedRanges();
  testCoalescing();
  testFullBlock();
  testRandomized();
  testBlockSizes();
  testNewBlockSizes();

  if (s_failures > 0)
  {
    std::cerr << s_failures << " checks failed" << std::endl;
    return EXIT_FAILURE;
  }

  std::cout << "memorySuballocator: all checks passed" << std::endl;

  return EXIT_SUCCESS;
}
