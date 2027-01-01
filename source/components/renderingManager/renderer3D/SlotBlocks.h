#ifndef VKE_SLOTBLOCKS_H
#define VKE_SLOTBLOCKS_H

#include "DrawRun.h"
#include "utilities/Bounds.h"
#include "utilities/ChangeMarks.h"
#include "utilities/Frustum.h"
#include <glm/common.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// A box around each s_blockSlots consecutive submission slots, so that a list and the caster bounds need not visit the
// slots one by one. No Vulkan, and no object is read through, so it can be checked headless.
//
// A block is refused only when every box in it would be. The block's box holds each of them, so along a plane's normal
// its furthest corner is at least as far as theirs. Frustum::intersects computes the two distances by the same
// operations, and rounding keeps the order of what each is given (a product with one factor, a sum), overflow included,
// so a block's distance cannot come out behind a plane that a member's is not behind. A box with a value that is not
// finite has no such order (NaN passes every comparison, and glm::min drops or keeps it by which side it is on), so its
// block is touched by every frustum and its slots are tested one by one.

namespace vke {

  inline constexpr uint32_t s_blockSlots = 64;

  // The blocks a frustum may touch, as SlotBlocks::query found them
  class TouchedBlocks {
  public:
    [[nodiscard]] bool any() const { return m_any; }

    // For a slot of the count the blocks were resized to
    [[nodiscard]] bool holds(const uint32_t slot) const { return m_blocks[slot / s_blockSlots] != 0; }

  private:
    friend class SlotBlocks;

    std::vector<uint8_t> m_blocks;
    bool m_any = false;
  };

  class SlotBlocks {
  public:
    // Before the slots are written: their number. Marks the blocks that gained or lost a slot.
    void resize(const size_t slots)
    {
      if (slots == m_slots)
      {
        return;
      }

      const size_t blocks = (slots + s_blockSlots - 1) / s_blockSlots;

      m_blocks.resize(blocks);
      m_marks.resize(blocks);

      if (blocks > m_refitted.capacity())
      {
        m_refitted.reserve(std::max(blocks, m_refitted.capacity() * 2));
      }

      for (size_t block = std::min(m_slots, slots) / s_blockSlots; block < blocks; ++block)
      {
        m_marks.mark(block);
      }

      m_slots = slots;
    }

    // The slot's box, or whether it is in the scene, is another. From any thread.
    void mark(const size_t slot) noexcept { m_marks.mark(slot / s_blockSlots); }

    void markAll() noexcept { m_marks.markAll(); }

    // After the slots are written: fits the blocks with a mark again. bounds and inScene are by slot, and
    // parallel(count, body) calls body(begin, end) for ranges that together are [0, count), from any threads. A call
    // that throws has lost marks, so the next one needs markAll.
    template <typename Parallel>
    void refit(const std::span<const AABB> bounds,
               const std::span<const uint32_t> inScene,
               Parallel&& parallel)
    {
      m_refitted.clear();

      for (size_t word = 0; word < ChangeMarks::wordsFor(m_blocks.size()); ++word)
      {
        for (uint64_t bits = m_marks.takeWord(word); bits != 0; bits &= bits - 1)
        {
          m_refitted.push_back(static_cast<uint32_t>(word * ChangeMarks::s_wordBits + std::countr_zero(bits)));
        }
      }

      parallel(static_cast<uint32_t>(m_refitted.size()), [&](const uint32_t begin, const uint32_t end) {
        for (uint32_t i = begin; i < end; ++i)
        {
          fit(m_refitted[i], bounds, inScene);
        }
      });
    }

    // The blocks the last refit fitted
    [[nodiscard]] std::span<const uint32_t> getRefitted() const { return m_refitted; }

    void query(const Frustum& frustum,
               TouchedBlocks& touched) const
    {
      touched.m_blocks.resize(m_blocks.size());
      touched.m_any = false;

      for (size_t i = 0; i < m_blocks.size(); ++i)
      {
        const bool may = m_blocks[i].unordered || frustum.intersects(m_blocks[i].all);

        touched.m_blocks[i] = may ? 1 : 0;
        touched.m_any = touched.m_any || may;
      }
    }

    // What expanding a box by both corners of every box of a slot in the scene that is not empty gives, in any order:
    // expand never takes a NaN over, so the blocks' boxes join to the same
    [[nodiscard]] AABB getSceneBounds() const
    {
      AABB total;

      for (const Block& block : m_blocks)
      {
        total.min = glm::min(total.min, block.scene.min);
        total.max = glm::max(total.max, block.scene.max);
      }

      return total;
    }

  private:
    struct Block {
      AABB all;
      AABB scene; // Of the slots in the scene alone, the shadow casters
      bool unordered = false; // Holds a box with a value that is not finite
    };

    [[nodiscard]] static bool isFinite(const AABB& box)
    {
      bool finite = true;

      for (int axis = 0; axis < 3; ++axis)
      {
        finite = finite && std::isfinite(box.min[axis]) && std::isfinite(box.max[axis]);
      }

      return finite;
    }

    static void add(AABB& total,
                    const AABB& box)
    {
      total.expand(box.min);
      total.expand(box.max);
    }

    void fit(const uint32_t index,
             const std::span<const AABB> bounds,
             const std::span<const uint32_t> inScene)
    {
      Block block;
      const size_t first = static_cast<size_t>(index) * s_blockSlots;
      const size_t end = std::min(m_slots, first + s_blockSlots);

      for (size_t slot = first; slot < end; ++slot)
      {
        const AABB& box = bounds[slot];

        // Nothing intersects it, and it casts nothing
        if (box.isEmpty())
        {
          continue;
        }

        block.unordered = block.unordered || !isFinite(box);
        add(block.all, box);

        if (inScene[slot])
        {
          add(block.scene, box);
        }
      }

      m_blocks[index] = block;
    }

    std::vector<Block> m_blocks;
    ChangeMarks m_marks; // By block
    std::vector<uint32_t> m_refitted;
    size_t m_slots = 0;
  };

  // SlotOrder::cut (DrawOrder.h) of a list culled to the frustum the blocks were queried with: the order is not walked
  // where none is touched, and visible is asked only about the slots of touched ones
  template <typename Order, typename Visible, typename Parallel>
  [[nodiscard]] uint32_t cutTouched(const Order& order,
                                    const TouchedBlocks& touched,
                                    const Visible& visible,
                                    Parallel&& parallel,
                                    std::vector<uint8_t>& isVisible,
                                    const std::span<uint32_t> drawSlots,
                                    const uint32_t offset,
                                    std::vector<DrawRun>& runs)
  {
    if (!touched.any())
    {
      return offset;
    }

    return order.cut([&](const uint32_t slot) { return touched.holds(slot) && visible(slot); }, parallel, isVisible,
                     drawSlots, offset, runs);
  }

} // namespace vke

#endif //VKE_SLOTBLOCKS_H
