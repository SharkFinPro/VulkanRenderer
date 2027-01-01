#ifndef VKE_DRAWORDER_H
#define VKE_DRAWORDER_H

#include "DrawRun.h"
#include "SlotChanges.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// Orders of scene slots kept between frames, which each pass's list is cut from. No Vulkan, and no object is read
// through, so it can be checked headless.

namespace vke {

  // Which of the ordered slots share a run, found once when their order changes rather than by every list
  class RunGroups {
  public:
    // sorted holds the DrawItems of the order, in it (drawsBefore), so that those that share a run are adjacent
    void assign(const std::span<const DrawItem> sorted)
    {
      m_groupOf.clear();
      m_runs.clear();

      for (size_t i = 0; i < sorted.size(); ++i)
      {
        const DrawItem& item = sorted[i];

        if (i == 0 || !sharesRun(sorted[i - 1], item))
        {
          m_runs.push_back({ item.model, item.material, item.maskValue, 0, 0, item.parameters, item.level, item.variant,
                             item.mesh, item.palette });
        }

        m_groupOf.push_back(static_cast<uint32_t>(m_runs.size() - 1));
      }
    }

    // By position in the order
    [[nodiscard]] std::span<const uint32_t> getGroupOf() const { return m_groupOf; }

    // A run of each group, with no instances yet
    [[nodiscard]] std::span<const DrawRun> getRuns() const { return m_runs; }

  private:
    std::vector<uint32_t> m_groupOf;
    std::vector<DrawRun> m_runs;
  };

  // Reused between the sorts of all orders
  struct OrderScratch {
    std::vector<DrawItem> items;
    std::vector<uint8_t> isMember; // By slot
  };

  // Slots in the order buildDrawRuns sorts their items into (drawsBefore), with the run each belongs to
  class SlotOrder {
  public:
    // Makes the order that of members, each below slotCount. makeItem(slot) gives a slot's item.
    template <typename MakeItem>
    void sort(const std::span<const uint32_t> members,
              const size_t slotCount,
              const MakeItem& makeItem,
              OrderScratch& scratch)
    {
      scratch.items.clear();
      scratch.isMember.assign(slotCount, 0);

      for (const uint32_t slot : members)
      {
        scratch.isMember[slot] = 1;
      }

      const auto take = [&](const uint32_t slot) {
        if (slot < slotCount && scratch.isMember[slot])
        {
          scratch.isMember[slot] = 0;
          scratch.items.push_back(makeItem(slot));
        }
      };

      // In the last order, which is this one's too unless a key changed: a sorted list is found sorted in one pass, and
      // drawsBefore ends on the slot, so where the items start does not change where they end
      std::ranges::for_each(m_slots, take);
      std::ranges::for_each(members, take);

      if (!std::ranges::is_sorted(scratch.items, drawsBefore))
      {
        std::ranges::sort(scratch.items, drawsBefore);
      }

      m_slots.clear();

      for (const DrawItem& item : scratch.items)
      {
        m_slots.push_back(item.slot);
      }

      m_groups.assign(scratch.items);
    }

    // Appends the runs of the slots that visible(slot) takes and writes those slots from offset, as buildDrawRuns does
    // with their items. parallel(count, body) calls body(begin, end) for ranges that together are [0, count), from any
    // threads. isVisible is reused storage. Returns the offset after the last slot written.
    template <typename Visible, typename Parallel>
    [[nodiscard]] uint32_t cut(const Visible& visible,
                               Parallel&& parallel,
                               std::vector<uint8_t>& isVisible,
                               const std::span<uint32_t> drawSlots,
                               const uint32_t offset,
                               std::vector<DrawRun>& runs) const
    {
      const auto count = static_cast<uint32_t>(m_slots.size());
      isVisible.resize(count);

      parallel(count, [&](const uint32_t begin, const uint32_t end) {
        for (uint32_t i = begin; i < end; ++i)
        {
          isVisible[i] = visible(m_slots[i]) ? 1 : 0;
        }
      });

      return write(isVisible, drawSlots, offset, runs);
    }

    [[nodiscard]] std::span<const uint32_t> getSlots() const { return m_slots; }

    [[nodiscard]] const RunGroups& getGroups() const { return m_groups; }

  private:
    [[nodiscard]] uint32_t write(const std::span<const uint8_t> isVisible,
                                 const std::span<uint32_t> drawSlots,
                                 const uint32_t offset,
                                 std::vector<DrawRun>& runs) const
    {
      const std::span<const DrawRun> groups = m_groups.getRuns();
      const std::span<const uint32_t> groupOf = m_groups.getGroupOf();

      // For every group at once, so that a list does not grow as more of them come into view
      runs.reserve(runs.size() + groups.size());

      uint32_t next = offset;
      auto last = static_cast<uint32_t>(groups.size());

      // A list that outgrows the buffer is cut short, as buildDrawRuns does
      for (size_t i = 0; i < m_slots.size() && next < drawSlots.size(); ++i)
      {
        if (!isVisible[i])
        {
          continue;
        }

        if (groupOf[i] != last)
        {
          last = groupOf[i];
          runs.push_back(groups[last]);
          runs.back().firstInstance = next;
        }

        ++runs.back().instanceCount;
        drawSlots[next++] = m_slots[i];
      }

      return next;
    }

    std::vector<uint32_t> m_slots;
    RunGroups m_groups;
  };

  // The order of one pipeline's slots, sorted again only when the slots, their parameters or what their items hold of
  // them changed
  class PipelineOrder {
  public:
    // members are the pipeline's slots, parameterIndices the parameters of every slot. changes tells of what else
    // makeItem reads.
    template <typename MakeItem>
    void update(const std::span<const uint32_t> members,
                const std::span<const uint32_t> parameterIndices,
                const SlotChanges& changes,
                const MakeItem& makeItem,
                OrderScratch& scratch)
    {
      if (m_sortedAt != 0 && !changes.changedSince(m_sortedAt) && isOf(members, parameterIndices))
      {
        return;
      }

      // Until the sort ends, in case it throws
      m_sortedAt = 0;

      m_members.assign(members.begin(), members.end());
      m_parameters.clear();

      for (const uint32_t slot : members)
      {
        m_parameters.push_back(parameterIndices[slot]);
      }

      m_order.sort(members, parameterIndices.size(), makeItem, scratch);

      m_sortedAt = changes.getFrame();
    }

    [[nodiscard]] const SlotOrder& get() const { return m_order; }

  private:
    [[nodiscard]] bool isOf(const std::span<const uint32_t> members,
                            const std::span<const uint32_t> parameterIndices) const
    {
      return std::ranges::equal(members, m_members) &&
             std::ranges::equal(members, m_parameters, {},
                                [parameterIndices](const uint32_t slot) { return parameterIndices[slot]; });
    }

    SlotOrder m_order;
    // What the order was sorted from, the parameters by member
    std::vector<uint32_t> m_members;
    std::vector<uint32_t> m_parameters;
    uint64_t m_sortedAt = 0; // The SlotChanges frame, or 0 while there is no order
  };

} // namespace vke

#endif //VKE_DRAWORDER_H
