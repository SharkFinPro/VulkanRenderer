#ifndef VKE_DRAWORDER_H
#define VKE_DRAWORDER_H

#include "DrawRun.h"
#include "SlotChanges.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <utility>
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
      clear();

      for (const DrawItem& item : sorted)
      {
        append(item);
      }
    }

    void clear()
    {
      m_groupOf.clear();
      m_runs.clear();
    }

    // Adds the next position of the order, in the last group when it shares that one's run
    void append(const DrawItem& item)
    {
      if (m_runs.empty() || !sharesRun(itemOf(m_runs.back(), 0), item))
      {
        m_runs.push_back({ item.model, item.material, item.maskValue, 0, 0, item.parameters, item.level, item.variant,
                           item.mesh, item.palette });
      }

      repeat(1);
    }

    // Adds the next positions to the last group
    void repeat(const size_t count)
    {
      m_groupOf.insert(m_groupOf.end(), count, static_cast<uint32_t>(m_runs.size() - 1));
    }

    // The item of a slot in the group of run, which holds every key of it
    [[nodiscard]] static DrawItem itemOf(const DrawRun& run,
                                         const uint32_t slot)
    {
      return { .model = run.model, .material = run.material, .maskValue = run.maskValue, .slot = slot, .mesh = run.mesh,
               .parameters = run.parameters, .level = run.level, .variant = run.variant, .palette = run.palette };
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
    std::vector<uint32_t> changed; // The members to put in place again
  };

  // Putting more than one in this many of an order's slots in place again costs as much as sorting it whole, or more
  inline constexpr size_t s_mergeShare = 2;

  [[nodiscard]] constexpr bool isWorthMerging(const size_t changed,
                                              const size_t count)
  {
    return changed * s_mergeShare <= count;
  }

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

    // The order sort would give now, where changes.take() took every slot whose item or membership may differ from when
    // the order was last made. changed are the taken slots that are members.
    template <typename MakeItem>
    void merge(const std::span<const uint32_t> changed,
               const SlotChanges& changes,
               const MakeItem& makeItem,
               OrderScratch& scratch)
    {
      scratch.items.clear();

      for (const uint32_t slot : changed)
      {
        scratch.items.push_back(makeItem(slot));
      }

      std::ranges::sort(scratch.items, drawsBefore);

      m_nextSlots.clear();
      m_nextGroups.clear();

      size_t from = 0;
      uint32_t lastGroup = s_noGroup;

      for (const DrawItem& item : scratch.items)
      {
        const size_t to = positionOf(item, from);
        keep(from, to, changes, lastGroup);
        m_nextSlots.push_back(item.slot);
        m_nextGroups.append(item);
        from = to;
      }

      keep(from, m_slots.size(), changes, lastGroup);

      m_slots.swap(m_nextSlots);
      std::swap(m_groups, m_nextGroups);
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
    static constexpr uint32_t s_noGroup = ~0u;

    // The first position from `from` on that does not draw before the item, by what the slots were sorted by
    [[nodiscard]] size_t positionOf(const DrawItem& item,
                                    const size_t from) const
    {
      const std::span<const DrawRun> groups = m_groups.getRuns();
      const std::span<const uint32_t> groupOf = m_groups.getGroupOf();

      const auto isBefore = [&](const uint32_t& slot) {
        return drawsBefore(RunGroups::itemOf(groups[groupOf[static_cast<size_t>(&slot - m_slots.data())]], slot), item);
      };

      // In doubling steps first, as the next item to put in place is mostly near where the last one went
      size_t low = from;
      size_t high = from;

      for (size_t step = 1; high < m_slots.size() && isBefore(m_slots[high]); step *= 2)
      {
        low = high + 1;
        high = std::min(low + step, m_slots.size());
      }

      const std::span<const uint32_t> between = std::span(m_slots).subspan(low, high - low);

      return low + static_cast<size_t>(std::ranges::partition_point(between, isBefore) - between.begin());
    }

    // Takes over the positions [from, to) but for those of slots that changed or are gone, a stretch of one group at a
    // time. lastGroup is the group of the last position taken over, or s_noGroup. An
    // item put in place between two of one group has its keys, so that the groups need not be forgotten there.
    void keep(const size_t from,
              const size_t to,
              const SlotChanges& changes,
              uint32_t& lastGroup)
    {
      const std::span<const uint32_t> groupOf = m_groups.getGroupOf();
      const auto isKept = [&](const size_t i) {
        return m_slots[i] < changes.getCount() && !changes.isTaken(m_slots[i]);
      };

      for (size_t i = from; i < to; ++i)
      {
        if (!isKept(i))
        {
          continue;
        }

        size_t end = i + 1;

        while (end < to && groupOf[end] == groupOf[i] && isKept(end))
        {
          ++end;
        }

        if (groupOf[i] != lastGroup)
        {
          lastGroup = groupOf[i];
          m_nextGroups.append(RunGroups::itemOf(m_groups.getRuns()[lastGroup], m_slots[i]));
          m_nextGroups.repeat(end - i - 1);
        }
        else
        {
          m_nextGroups.repeat(end - i);
        }

        m_nextSlots.insert(m_nextSlots.end(), m_slots.begin() + static_cast<std::ptrdiff_t>(i),
                           m_slots.begin() + static_cast<std::ptrdiff_t>(end));
        i = end - 1;
      }
    }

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
    // What merge writes, then swapped with the above
    std::vector<uint32_t> m_nextSlots;
    RunGroups m_nextGroups;
  };

  // When an order was last brought up to date, and so how it can be again
  class OrderFrame {
  public:
    // Whether nothing its items hold changed since; it is then up to date in this frame too
    [[nodiscard]] bool keep(const SlotChanges& changes)
    {
      if (m_frame == 0 || changes.changedSince(m_frame))
      {
        return false;
      }

      m_frame = changes.getFrame();

      return true;
    }

    // Starts bringing the order up to date, returning whether the taken slots are all it lacks. It is not up to date
    // until finish, in case that throws.
    [[nodiscard]] bool begin(const SlotChanges& changes)
    {
      const bool taken = m_frame != 0 && m_frame == changes.getTakenSince() && !changes.isAllTaken();
      m_frame = 0;

      return taken;
    }

    void finish(const SlotChanges& changes)
    {
      m_frame = changes.getFrame();
    }

  private:
    uint64_t m_frame = 0; // The SlotChanges frame, or 0 while there is no order
  };

  // The order of the scene entries' slots, sorted again only when what their items hold of them changed, and then, where
  // few slots did, by putting those in place
  class SceneOrder {
  public:
    // inScene is by slot, and changes tells of it and of what else makeItem reads, after its take
    template <typename MakeItem>
    void update(const std::span<const uint32_t> inScene,
                const SlotChanges& changes,
                const MakeItem& makeItem,
                OrderScratch& scratch)
    {
      if (m_frame.keep(changes))
      {
        return;
      }

      const bool taken = m_frame.begin(changes);
      scratch.changed.clear();

      if (taken && isWorthMerging(changes.getTaken().size(), inScene.size()))
      {
        std::ranges::copy_if(changes.getTaken(), std::back_inserter(scratch.changed),
                             [inScene](const uint32_t slot) { return inScene[slot] != 0; });
        m_order.merge(scratch.changed, changes, makeItem, scratch);
      }
      else
      {
        for (uint32_t slot = 0; slot < inScene.size(); ++slot)
        {
          if (inScene[slot])
          {
            scratch.changed.push_back(slot);
          }
        }

        m_order.sort(scratch.changed, inScene.size(), makeItem, scratch);
      }

      m_frame.finish(changes);
    }

    [[nodiscard]] const SlotOrder& get() const { return m_order; }

  private:
    SlotOrder m_order;
    OrderFrame m_frame;
  };

  // The order of one pipeline's slots, sorted again only when the slots, their parameters or what their items hold of
  // them changed, and whole only for the first two or when many of the last did
  class PipelineOrder {
  public:
    // members are the pipeline's slots, parameterIndices the parameters of every slot. changes tells of what else
    // makeItem reads, after its take.
    template <typename MakeItem>
    void update(const std::span<const uint32_t> members,
                const std::span<const uint32_t> parameterIndices,
                const SlotChanges& changes,
                const MakeItem& makeItem,
                OrderScratch& scratch)
    {
      const bool same = isOf(members, parameterIndices);

      if (same && m_frame.keep(changes))
      {
        return;
      }

      const bool taken = m_frame.begin(changes);

      if (!same || !taken || !merge(changes, makeItem, scratch))
      {
        sort(members, parameterIndices, makeItem, scratch);
      }

      m_frame.finish(changes);
    }

    [[nodiscard]] const SlotOrder& get() const { return m_order; }

  private:
    // Where the members and their parameters are those the order was sorted from. Returns false when too many changed.
    template <typename MakeItem>
    [[nodiscard]] bool merge(const SlotChanges& changes,
                             const MakeItem& makeItem,
                             OrderScratch& scratch)
    {
      scratch.changed.clear();
      std::ranges::copy_if(m_members, std::back_inserter(scratch.changed),
                           [&changes](const uint32_t slot) { return changes.isTaken(slot); });

      if (!isWorthMerging(scratch.changed.size(), m_members.size()))
      {
        return false;
      }

      if (!scratch.changed.empty())
      {
        m_order.merge(scratch.changed, changes, makeItem, scratch);
      }

      return true;
    }

    template <typename MakeItem>
    void sort(const std::span<const uint32_t> members,
              const std::span<const uint32_t> parameterIndices,
              const MakeItem& makeItem,
              OrderScratch& scratch)
    {
      m_members.assign(members.begin(), members.end());
      m_parameters.clear();

      for (const uint32_t slot : members)
      {
        m_parameters.push_back(parameterIndices[slot]);
      }

      m_order.sort(members, parameterIndices.size(), makeItem, scratch);
    }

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
    OrderFrame m_frame;
  };

} // namespace vke

#endif //VKE_DRAWORDER_H
