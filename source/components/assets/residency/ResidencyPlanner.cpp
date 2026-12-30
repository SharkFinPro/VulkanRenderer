#include "ResidencyPlanner.h"
#include <algorithm>

namespace vke {

  uint32_t ResidencyPlanner::add(const ResidencySize& size,
                                 const uint32_t residentLevels)
  {
    const auto levels = static_cast<uint8_t>(residentLevels);

    Item item;
    item.size = size;
    item.residentLevels = levels;
    item.targetLevels = levels;
    item.demand.levels = levels;
    item.demand.levelsFrame = m_frame;

    m_idle = m_idle && levels >= size.maxLevels;

    if (!m_freeIndices.empty())
    {
      const uint32_t index = m_freeIndices.back();
      m_freeIndices.pop_back();
      m_items[index] = item;

      return index;
    }

    m_items.push_back(item);

    return static_cast<uint32_t>(m_items.size() - 1);
  }

  const ResidencyPlanner::Item& ResidencyPlanner::getItem(const uint32_t index) const
  {
    return m_items[index];
  }

  uint32_t ResidencyPlanner::getItemCount() const
  {
    return static_cast<uint32_t>(m_items.size());
  }

  void ResidencyPlanner::setSize(const uint32_t index,
                                 const ResidencySize& size)
  {
    Item& item = m_items[index];

    // The bytes of a change under way are counted by the size it began with
    const bool counted = item.changing;

    if (counted)
    {
      uncountChange(item);
    }

    item.size = size;

    if (counted)
    {
      const uint64_t from = size.bytesOf(item.residentLevels);
      const uint64_t to = size.bytesOf(item.targetLevels);

      m_growingBytes += to - std::min(from, to);
      m_shrinkingBytes += from - std::min(from, to);
    }

    m_idle = false;
  }

  void ResidencyPlanner::setControl(const uint32_t index,
                                    const ResidencyControl control)
  {
    Item& item = m_items[index];

    if (item.control == ResidencyControl::application && control != ResidencyControl::application)
    {
      // What it has says nothing of what is needed
      item.demand = { .levels = item.targetLevels, .levelsFrame = m_frame };
    }

    item.control = control;
    m_idle = false;
  }

  void ResidencyPlanner::requestLevels(const uint32_t index,
                                       const uint32_t levels,
                                       Assets& assets)
  {
    m_items[index].stuck = false;
    m_items[index].failures = 0;

    startChange(index, levels, assets);
  }

  bool ResidencyPlanner::preload(const uint32_t index,
                                 const uint32_t levels,
                                 const Memory& memory,
                                 Assets& assets)
  {
    m_memory = memory;

    Item& item = m_items[index];
    const uint32_t wanted = std::clamp<uint32_t>(levels, item.size.floorLevels, item.size.maxLevels);

    if (wanted > item.targetLevels)
    {
      const uint64_t bytes = item.size.bytesOf(wanted) - item.size.bytesOf(item.targetLevels);

      if (mostExpectedBytes() + bytes > residencyMarks(m_memory.budgetBytes).refine)
      {
        return false;
      }

      requestLevels(index, wanted, assets);
    }

    if (wanted >= item.demand.levels || item.demand.fresh)
    {
      item.demand.hold(wanted, m_frame + s_preloadHoldFrames);
    }

    return true;
  }

  uint64_t ResidencyPlanner::leastExpectedBytes() const
  {
    uint64_t leaving = m_shrinkingBytes;

    for (const uint64_t bytes : m_settlingBytes)
    {
      leaving += bytes;
    }

    return m_memory.usedBytes - std::min(m_memory.usedBytes, leaving);
  }

  uint64_t ResidencyPlanner::mostExpectedBytes() const
  {
    return m_memory.usedBytes + m_growingBytes;
  }

  void ResidencyPlanner::startChange(const uint32_t index,
                                     const uint32_t levels,
                                     Assets& assets)
  {
    Item& item = m_items[index];

    if (item.changing)
    {
      uncountChange(item);
    }
    else
    {
      m_underWay.push_back(index);
    }

    item.changing = true;
    item.targetLevels = static_cast<uint8_t>(levels);

    const uint64_t from = item.size.bytesOf(item.residentLevels);
    const uint64_t to = item.size.bytesOf(levels);

    m_growingBytes += to - std::min(from, to);
    m_shrinkingBytes += from - std::min(from, to);

    m_idle = false;
    assets.change(index, levels);
  }

  void ResidencyPlanner::uncountChange(const Item& item)
  {
    const uint64_t from = item.size.bytesOf(item.residentLevels);
    const uint64_t to = item.size.bytesOf(item.targetLevels);

    m_growingBytes -= to - std::min(from, to);
    m_shrinkingBytes -= from - std::min(from, to);
  }

  ResidencyStatistics ResidencyPlanner::update(const Memory& memory,
                                               const bool decide,
                                               Assets& assets)
  {
    m_memory = memory;
    m_statistics.refined = 0;
    m_statistics.shrunk = 0;
    m_statistics.refineBytes = 0;

    if (decide)
    {
      ++m_frame;
      m_settlingBytes[m_frame % s_settleFrames] = 0;
    }

    followChanges(assets);

    const bool crowded = leastExpectedBytes() > residencyMarks(memory.budgetBytes).high;

    m_idle = m_idle && !crowded;

    if (!decide || m_items.empty() || (m_idle && m_frame % s_idleInterval != 0))
    {
      return m_statistics;
    }

    sweep(crowded || m_shedding || m_starvedBytes > 0, assets);

    return m_statistics;
  }

  void ResidencyPlanner::sweep(const bool urgent,
                               Assets& assets)
  {
    const auto count = static_cast<uint32_t>(m_items.size());

    m_sweep.next = std::min(m_sweep.next, count);

    const uint32_t end = std::min(m_sweep.next + (urgent ? s_urgentSlice : s_slice), count);

    while (m_sweep.next < end)
    {
      visit(m_sweep.next++, assets);
    }

    if (end == count)
    {
      finishSweep(assets);
    }
  }

  bool ResidencyPlanner::wantsDemand() const
  {
    return !m_items.empty() && (!m_idle || (m_frame + 1) % s_idleInterval == 0);
  }

  void ResidencyPlanner::followChanges(Assets& assets)
  {
    std::erase_if(m_underWay, [&](const uint32_t index) {
      Item& item = m_items[index];
      const ResidencySample sample = assets.sample(index);

      // Taken from the asset here, so the sweep does not see it
      if (sample.demandedLevels > 0)
      {
        item.demand.note(sample.demandedLevels, sample.seen, m_frame);
      }

      if (!sample.gone && sample.changing)
      {
        return false;
      }

      uncountChange(item);

      if (sample.gone)
      {
        forget(index);
      }
      else
      {
        endChange(item, sample);
      }

      return true;
    });
  }

  void ResidencyPlanner::endChange(Item& item,
                                   const ResidencySample& sample)
  {
    const uint32_t before = item.residentLevels;

    if (sample.residentLevels < before)
    {
      m_settlingBytes[m_frame % s_settleFrames] += item.size.bytesOf(before) - item.size.bytesOf(sample.residentLevels);
    }
    else if (sample.residentLevels > before)
    {
      item.refinedFrame = m_frame;
      item.failures = 0;
    }

    item.changing = false;
    item.residentLevels = static_cast<uint8_t>(sample.residentLevels);
    item.targetLevels = item.residentLevels;
    item.stuck = sample.failure == ResidencySample::Failure::source;

    if (sample.failure == ResidencySample::Failure::memory)
    {
      const uint64_t delay = s_refineRetryFrames << std::min<uint32_t>(item.failures, 8);

      item.retryFrame = m_frame + std::min(delay, s_longestRetryFrames);
      item.failures = static_cast<uint8_t>(std::min(item.failures + 1, 8));
    }
  }

  void ResidencyPlanner::visit(const uint32_t index,
                               Assets& assets)
  {
    Item& item = m_items[index];

    if (item.gone)
    {
      return;
    }

    const ResidencySample sample = assets.sample(index);

    if (sample.gone)
    {
      // followChanges forgets one that changes
      if (!item.changing)
      {
        forget(index);
      }

      return;
    }

    item.demand.note(sample.demandedLevels, sample.seen, m_frame);

    m_sweep.targetBytes += item.size.bytesOf(item.targetLevels);

    if (!isManaged(item))
    {
      m_sweep.totals.addFixed(item.size.bytesOf(item.targetLevels));
      return;
    }

    m_sweep.totals.add(item.size, item.demand, item.control == ResidencyControl::pinned ? item.targetLevels : 0);
    m_sweep.reduced += item.targetLevels < item.size.maxLevels ? 1 : 0;

    const uint32_t lacking = shortfall(item);

    m_sweep.belowDemand += lacking > 0 ? 1 : 0;
    m_sweep.worstShortfall = std::max(m_sweep.worstShortfall, lacking);

    addCandidate(index, item);
  }

  void ResidencyPlanner::addCandidate(const uint32_t index,
                                      const Item& item)
  {
    const uint32_t goal = residencyGoal(item.size, item.demand, m_withheld);

    ResidencyCandidate candidate {
      .index = index,
      .seen = item.demand.seen,
      .demandFrame = item.demand.levelsFrame
    };

    if (item.residentLevels > goal && mayShrink(item))
    {
      candidate.levels = item.residentLevels - goal;
      m_sweep.shrinks.add(candidate);
    }
    else if (const bool lacks = shortfall(item) > 0; (lacks || item.residentLevels < goal) && mayRefine(item))
    {
      candidate.extra = item.residentLevels >= goal;
      candidate.levels = (candidate.extra ? item.demand.levels : goal) - item.residentLevels;
      candidate.visible = lacks;
      m_sweep.refines.add(candidate);
    }
  }

  uint32_t ResidencyPlanner::shortfall(const Item& item)
  {
    const uint32_t wanted = item.demand.seen ? std::min(item.demand.levels, item.size.maxLevels) : 0;

    return wanted - std::min<uint32_t>(wanted, item.residentLevels);
  }

  bool ResidencyPlanner::isManaged(const Item& item)
  {
    return item.control != ResidencyControl::application && !item.stuck;
  }

  bool ResidencyPlanner::mayShrink(const Item& item) const
  {
    return item.control == ResidencyControl::automatic && !item.gone && !item.stuck && !item.changing &&
           (item.refinedFrame == 0 || m_frame >= item.refinedFrame + s_refinedDwellFrames);
  }

  bool ResidencyPlanner::mayRefine(const Item& item) const
  {
    // What nothing has drawn yet has what it came with
    return isManaged(item) && !item.gone && !item.changing && !item.demand.fresh && m_frame >= item.retryFrame;
  }

  void ResidencyPlanner::finishSweep(Assets& assets)
  {
    const ResidencyMarks marks = residencyMarks(m_memory.budgetBytes);

    updateWithheld(marks);

    shrink(marks, assets);
    refine(marks, assets);

    m_statistics.belowDemand = m_sweep.belowDemand;
    m_statistics.worstShortfall = m_sweep.worstShortfall;
    m_statistics.withheldLevels = m_withheld;

    m_idle = m_sweep.reduced == 0 && m_underWay.empty() && !m_shedding && m_withheld == 0;
    m_sweep = {};
  }

  void ResidencyPlanner::updateWithheld(const ResidencyMarks& marks)
  {
    // What the process holds beside these assets
    const uint64_t expected = leastExpectedBytes();
    const uint64_t held = m_sweep.targetBytes - std::min(m_sweep.targetBytes, m_growingBytes);
    const uint64_t others = expected - std::min(expected, held);
    const auto room = [others](const uint64_t mark) { return mark - std::min(mark, others); };

    // Where the rest takes nearly all of the budget there is no room up to the low mark, but still some for a few
    // levels
    const uint64_t most = room(marks.refine);
    const uint64_t least = std::max(room(marks.low), most / 4 * 3);

    const uint32_t withheld = nextWithheldLevels(m_sweep.totals, m_withheld, most, least,
                                                 m_frame >= m_withheldFrame + s_withheldDwellFrames);

    if (withheld != m_withheld)
    {
      m_withheld = withheld;
      m_withheldFrame = m_frame;
    }
  }

  void ResidencyPlanner::shrink(const ResidencyMarks& marks,
                                Assets& assets)
  {
    const uint64_t expected = leastExpectedBytes();
    const auto over = [expected](const uint64_t more, const uint64_t mark) {
      return expected + more - std::min(expected + more, mark);
    };

    m_shedding = expected > marks.high || (m_shedding && expected > marks.low);

    const uint64_t shed = m_shedding ? over(0, marks.low) : 0;
    const uint64_t starved = m_starvedBytes > 0 ? over(m_starvedBytes, marks.refine) : 0;
    const bool any = shrinkBy(std::max(shed, starved), 0, assets);

    // Nobody has anything to spare. Whoever has some later keeps it until use is above the high mark again.
    m_shedding = m_shedding && (any || !m_underWay.empty() || expected > marks.high);

    // Those with two levels more than others that lack one share them
    if (!any && m_starvedExtraBytes > 0)
    {
      shrinkBy(over(m_starvedExtraBytes, marks.refine), 1, assets);
    }
  }

  bool ResidencyPlanner::shrinkBy(uint64_t bytes,
                                  const uint32_t above,
                                  Assets& assets)
  {
    bool any = false;

    for (const ResidencyCandidate& candidate : m_sweep.shrinks)
    {
      if (bytes == 0 || m_underWay.size() >= s_maxUnderWay)
      {
        break;
      }

      const Item& item = m_items[candidate.index];
      const uint32_t goal = residencyGoal(item.size, item.demand, m_withheld) + above;

      // Seen some frames ago, and what is withheld may be another by now
      if (item.residentLevels <= goal || !mayShrink(item))
      {
        continue;
      }

      bytes -= std::min(bytes, item.size.bytesOf(item.residentLevels) - item.size.bytesOf(goal));

      startChange(candidate.index, goal, assets);
      ++m_statistics.shrunk;
      any = true;
    }

    return any;
  }

  void ResidencyPlanner::refine(const ResidencyMarks& marks,
                                Assets& assets)
  {
    m_starvedBytes = 0;
    m_starvedExtraBytes = 0;

    for (const ResidencyCandidate& candidate : m_sweep.refines)
    {
      const Item& item = m_items[candidate.index];
      const uint32_t goal = refineStep(item.residentLevels, std::min<uint32_t>(
        residencyGoal(item.size, item.demand, m_withheld) + (candidate.extra ? 1 : 0), item.size.maxLevels));

      if (item.residentLevels >= goal || !mayRefine(item))
      {
        continue;
      }

      const uint64_t bytes = item.size.bytesOf(goal) - item.size.bytesOf(item.residentLevels);

      if (m_starvedBytes + m_starvedExtraBytes > 0 || mostExpectedBytes() + bytes > marks.refine)
      {
        // Those after it wait too, or small ones would keep taking the room it needs
        (candidate.extra ? m_starvedExtraBytes : m_starvedBytes) += bytes;
        continue;
      }

      if (m_underWay.size() >= s_maxUnderWay)
      {
        return;
      }

      if (!fitsUnderWay(bytes, candidate.visible))
      {
        continue;
      }

      startChange(candidate.index, goal, assets);
      ++m_statistics.refined;
      m_statistics.refineBytes += bytes;
    }
  }

  bool ResidencyPlanner::fitsUnderWay(const uint64_t bytes,
                                      const bool visible) const
  {
    const uint64_t limit = visible ? s_maxRefineBytes : s_maxRefineBytes / 2;

    // What is larger than the limit goes alone. What is small does not wait for what is large.
    return m_growingBytes == 0 || m_growingBytes + bytes <= limit || bytes <= s_smallRefineBytes;
  }

  void ResidencyPlanner::forget(const uint32_t index)
  {
    m_items[index] = {};
    m_items[index].gone = true;
    m_freeIndices.push_back(index);
  }

} // namespace vke
