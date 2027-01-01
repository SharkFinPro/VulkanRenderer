#ifndef VKE_SLOTBLOCKS_H
#define VKE_SLOTBLOCKS_H

#include "utilities/Bounds.h"
#include "utilities/ChangeMarks.h"
#include "utilities/Frustum.h"
#include <glm/common.hpp>
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// A box around each s_blockSlots consecutive submission slots, so that a list that has none of them in view and the
// caster bounds need not visit the slots one by one. No Vulkan, and no object is read through, so it can be checked
// headless.
//
// A block is refused only when every box in it would be. The block's box holds each of them, so along a plane's normal
// its furthest corner is at least as far as theirs. Frustum::intersects computes the two distances by the same
// operations, and rounding keeps the order of what each is given (a product with one factor, a sum), overflow included,
// so a block's distance cannot come out behind a plane that a member's is not behind. A box with a value that is not
// finite has no such order (NaN passes every comparison, and glm::min drops or keeps it by which side it is on), so its
// block is touched by every frustum.

namespace vke {

  inline constexpr uint32_t s_blockSlots = 64;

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

    // False only where the frustum would refuse the box of every slot
    [[nodiscard]] bool mayTouch(const Frustum& frustum) const
    {
      return std::ranges::any_of(m_blocks, [&frustum](const Block& block) {
        return block.unordered || frustum.intersects(block.all);
      });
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

    // The join of the boxes that are not empty: nothing intersects an empty one, and it casts nothing. wanted is by slot,
    // or empty for every slot.
    [[nodiscard]] static AABB join(const std::span<const AABB> bounds,
                                   const std::span<const uint32_t> wanted)
    {
      AABB total;

      for (size_t i = 0; i < bounds.size(); ++i)
      {
        if (!bounds[i].isEmpty() && (wanted.empty() || wanted[i]))
        {
          total.expand(bounds[i].min);
          total.expand(bounds[i].max);
        }
      }

      return total;
    }

    void fit(const uint32_t index,
             const std::span<const AABB> bounds,
             const std::span<const uint32_t> inScene)
    {
      const size_t first = static_cast<size_t>(index) * s_blockSlots;
      const size_t count = std::min<size_t>(s_blockSlots, m_slots - first);
      const std::span<const AABB> boxes = bounds.subspan(first, count);
      const std::span<const uint32_t> scene = inScene.subspan(first, count);

      // Every frame for every slot where all move: one pass without calls, for the usual block. Zero times a value that
      // is not finite is NaN, which no sum loses.
      glm::vec3 zero(0.0f);
      AABB all;
      bool whole = true;

      for (size_t i = 0; i < count; ++i)
      {
        zero += boxes[i].min * 0.0f + boxes[i].max * 0.0f;
        all.min = glm::min(all.min, boxes[i].min);
        all.max = glm::max(all.max, boxes[i].max);
        whole = whole && scene[i] != 0 && !boxes[i].isEmpty();
      }

      // Also for an empty box, which is not finite by default
      const bool unordered = zero != glm::vec3(0.0f);

      m_blocks[index] = {
        .all = whole && !unordered ? all : join(boxes, {}),
        .scene = whole && !unordered ? all : join(boxes, scene),
        .unordered = unordered && holdsUnordered(boxes)
      };
    }

    // Whether a box that is not empty has a value that is not finite
    [[nodiscard]] static bool holdsUnordered(const std::span<const AABB> boxes)
    {
      return std::ranges::any_of(boxes, [](const AABB& box) {
        return !box.isEmpty() && box.min * 0.0f + box.max * 0.0f != glm::vec3(0.0f);
      });
    }

    std::vector<Block> m_blocks;
    ChangeMarks m_marks; // By block
    std::vector<uint32_t> m_refitted;
    size_t m_slots = 0;
  };

} // namespace vke

#endif //VKE_SLOTBLOCKS_H
