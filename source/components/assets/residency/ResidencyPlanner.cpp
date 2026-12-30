#include "ResidencyPlanner.h"
#include <algorithm>
#include <span>

namespace vke {

  namespace {

    // How far value is past limit
    [[nodiscard]] constexpr uint64_t excess(const uint64_t value,
                                            const uint64_t limit)
    {
      return value - std::min(value, limit);
    }

    // What has to go for wanted bytes more, if any are
    [[nodiscard]] constexpr uint64_t missing(const uint64_t wanted,
                                             const uint64_t used,
                                             const uint64_t limit)
    {
      return wanted > 0 ? excess(used + wanted, limit) : 0;
    }

  } // namespace

  uint32_t ResidencyPlanner::add(const ResidencySize& size,
                                 const uint32_t residentLevels,
                                 const uint8_t residentTimes)
  {
    const auto levels = static_cast<uint8_t>(residentLevels);

    Item item;
    item.size = size;
    item.residentLevels = levels;
    item.targetLevels = levels;
    item.residentTimes = residentTimes;
    item.targetTimes = residentTimes;
    item.demand.levels = levels;
    item.demand.levelsFrame = m_frame;

    m_residentBytes += item.residentBytes();
    m_targetBytes += item.targetBytes();
    m_fullBytes += size.bytes;
    m_idle = m_idle && levels >= size.maxLevels;

    m_alerts.reserve(m_items.size() + 1);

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

  uint32_t ResidencyPlanner::knownLevels(const uint32_t index) const
  {
    const Item& item = m_items[index];
    const uint32_t levels = std::max({ item.residentLevels, item.targetLevels, item.demand.levels });

    return levels >= item.size.maxLevels ? item.size.levels : levels;
  }

  DemandAlerts& ResidencyPlanner::getAlerts()
  {
    return m_alerts;
  }

  void ResidencyPlanner::setMaxLevels(const uint32_t index,
                                      const uint32_t maxLevels)
  {
    m_items[index].size.maxLevels = static_cast<uint8_t>(maxLevels);
    m_idle = false;
  }

  void ResidencyPlanner::setFloorLevels(const uint32_t index,
                                        const uint32_t floorLevels)
  {
    m_items[index].size.floorLevels = static_cast<uint8_t>(floorLevels);
    m_idle = false;
  }

  bool ResidencyPlanner::setSize(const uint32_t index,
                                 const ResidencySize& size,
                                 const uint32_t residentLevels)
  {
    Item& item = m_items[index];
    const auto levels = static_cast<uint8_t>(residentLevels);

    if (item.changing)
    {
      return false;
    }

    m_fullBytes = m_fullBytes - item.size.bytes + size.bytes;
    m_residentBytes = m_residentBytes - item.residentBytes() + size.bytesOf(levels);
    m_targetBytes = m_targetBytes - item.targetBytes() + size.bytesOf(levels);

    const uint64_t reservedUntil = item.demand.reservedLevels > 0 ? item.demand.reservedUntil : 0;

    item.size = size;
    item.residentLevels = levels;
    item.targetLevels = levels;
    item.residentTimes = 1;
    item.targetTimes = 1;
    item.demand = {
      .levels = levels,
      .reservedLevels = reservedUntil > 0 ? size.levels : uint8_t { 0 },
      .reservedUntil = reservedUntil,
      .levelsFrame = m_frame
    };
    m_idle = false;

    return true;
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
    forgetFailures(item);
    m_idle = false;
  }

  void ResidencyPlanner::requestLevels(const uint32_t index,
                                       const uint32_t levels,
                                       Assets& assets)
  {
    forgetFailures(m_items[index]);

    startChange(index, levels, assets);
  }

  bool ResidencyPlanner::preload(const uint32_t index,
                                 const uint32_t levels,
                                 const Memory& memory,
                                 Assets& assets)
  {
    m_memory = memory;

    const Item& item = m_items[index];
    const uint32_t wanted = std::clamp<uint32_t>(levels, item.size.floorLevels, item.size.maxLevels);

    if (wanted > item.targetLevels)
    {
      const uint64_t whole = item.size.bytesOf(wanted);

      if (!fitsBudget(excess(whole, item.targetBytes())) || !fitsBeside(whole))
      {
        return false;
      }

      requestLevels(index, wanted, assets);
    }

    // First, as it forgets what the application had asked for
    if (item.control == ResidencyControl::application)
    {
      setControl(index, ResidencyControl::automatic);
    }

    m_items[index].demand.reserve(wanted, m_frame);

    return true;
  }

  bool ResidencyPlanner::convert(const uint32_t index,
                                 Assets& assets)
  {
    const Item& item = m_items[index];

    if (item.changing)
    {
      return true;
    }

    if (item.gone || !isWorthConverting(item))
    {
      return false;
    }

    const uint64_t bytes = item.size.bytesOf(item.residentLevels);
    const bool fits = fitsUnderWay(bytes, false) && fitsConversion(bytes) && m_underWay.size() < s_maxUnderWay;

    if (fits && m_updates >= item.retryUpdate)
    {
      startChange(index, item.residentLevels, assets);
    }

    return true;
  }

  bool ResidencyPlanner::isWorthConverting(const Item& item)
  {
    return item.residentBytes() - item.size.bytesOf(item.residentLevels) >= s_leastConversionBytes;
  }

  uint64_t ResidencyPlanner::bytesToConvert(const Item& item)
  {
    const bool expected = item.failures == 0 && isWorthConverting(item);

    return expected ? item.targetBytes() - item.size.bytesOf(item.targetLevels) : 0;
  }

  UnconvertedLevels ResidencyPlanner::unconvertedLevels(const Item& item)
  {
    const bool stays = item.failures > 0 || !isWorthConverting(item);

    return stays ? UnconvertedLevels { .count = item.residentLevels, .times = item.residentTimes }
                 : UnconvertedLevels {};
  }

  uint64_t ResidencyPlanner::reclaim(const uint64_t bytes,
                                     Assets& assets)
  {
    uint64_t freed = endChangesNow(assets);
    Taken taken { .lost = true };

    // More than once where some could not give what they were to, which the others have to make up for
    while (freed < bytes && (taken.bytes > 0 || taken.lost))
    {
      taken = takeEvenly(bytes - freed, assets);
      freed += taken.bytes;
    }

    return freed;
  }

  ResidencyPlanner::Taken ResidencyPlanner::takeEvenly(const uint64_t bytes,
                                                       Assets& assets)
  {
    const uint32_t withheld = withheldToFree(bytes);
    Taken taken;

    for (uint32_t index = 0; index < m_items.size() && taken.bytes < bytes; ++index)
    {
      const uint32_t kept = levelsKept(m_items[index], withheld);

      if (kept < m_items[index].residentLevels)
      {
        taken.bytes += changeNow(index, kept, assets);
        taken.lost = taken.lost || isStuck(m_items[index]);
      }
    }

    return taken;
  }

  uint64_t ResidencyPlanner::endChangesNow(Assets& assets)
  {
    uint64_t freed = 0;

    for (const uint32_t index : m_underWay)
    {
      Item& item = m_items[index];
      const uint32_t levels = std::min(item.residentLevels, item.targetLevels);

      uncountChange(item);
      freed += item.changeBytes;
      freed += changeNow(index, levels, assets);

      item.changing = false;
      item.changeBytes = 0;
    }

    m_underWay.clear();

    return freed;
  }

  uint64_t ResidencyPlanner::changeNow(const uint32_t index,
                                       const uint32_t levels,
                                       Assets& assets)
  {
    Item& item = m_items[index];
    const uint64_t before = item.residentBytes();
    const ChangedNow changed = assets.changeNow(index, levels);

    m_targetBytes -= item.targetBytes();

    item.residentLevels = static_cast<uint8_t>(changed.levels);
    item.residentTimes = changed.residentTimes;
    item.targetLevels = item.residentLevels;
    item.targetTimes = item.residentTimes;

    const uint64_t after = item.residentBytes();

    m_residentBytes = m_residentBytes - before + after;
    m_targetBytes += after;
    m_idle = false;

    if (changed.lost)
    {
      item.stuck = true;
      waitToRetry(item, ResidencySample::Failure::source);
    }

    return excess(before, after);
  }

  bool ResidencyPlanner::isStuck(const Item& item) const
  {
    return item.stuck && m_updates < item.retryUpdate;
  }

  uint32_t ResidencyPlanner::levelsKept(const Item& item,
                                        const uint32_t withheld) const
  {
    const bool may = item.control == ResidencyControl::automatic && !item.gone && !isStuck(item);

    return may ? std::min<uint32_t>(item.residentLevels, residencyGoal(item.size, item.demand, withheld))
               : item.residentLevels;
  }

  uint32_t ResidencyPlanner::withheldToFree(const uint64_t bytes) const
  {
    for (uint32_t withheld = 0; withheld < s_maxWithheldLevels; ++withheld)
    {
      uint64_t freed = 0;

      for (const Item& item : m_items)
      {
        freed += item.residentBytes() - item.size.bytesOf(levelsKept(item, withheld)) * item.residentTimes;
      }

      if (freed >= bytes)
      {
        return withheld;
      }
    }

    return s_maxWithheldLevels;
  }

  uint64_t ResidencyPlanner::otherBytes() const
  {
    const uint64_t used = residencyUsedBytes(m_memory.usedBytes, m_memory.spareBytes, m_memory.budgetBytes);

    return excess(used, m_residentBytes + m_changes.allocated + settlingBytes());
  }

  uint64_t ResidencyPlanner::settlingBytes() const
  {
    uint64_t sum = 0;

    for (const uint64_t bytes : m_settlingBytes)
    {
      sum += bytes;
    }

    return sum;
  }

  uint64_t ResidencyPlanner::settledBytes() const
  {
    return otherBytes() + m_targetBytes;
  }

  uint64_t ResidencyPlanner::peakBytes() const
  {
    return m_memory.usedBytes + m_changes.coming;
  }

  ResidencyPlanner::UnderWay ResidencyPlanner::bytesUnderWay(const Item& item)
  {
    const bool converts = item.targetTimes != item.residentTimes;
    // What is converted takes nothing over from what is there
    const uint64_t from = converts ? 0 : item.residentBytes();
    const uint64_t to = !converts && item.targetLevels == item.residentLevels ? 0 : item.targetBytes();

    return {
      .gained = excess(to, from),
      .allocated = item.changeBytes,
      .coming = to - std::min(item.changeBytes, to)
    };
  }

  void ResidencyPlanner::countChange(const Item& item)
  {
    const UnderWay bytes = bytesUnderWay(item);

    m_changes.gained += bytes.gained;
    m_changes.allocated += bytes.allocated;
    m_changes.coming += bytes.coming;
  }

  void ResidencyPlanner::uncountChange(const Item& item)
  {
    const UnderWay bytes = bytesUnderWay(item);

    m_changes.gained -= bytes.gained;
    m_changes.allocated -= bytes.allocated;
    m_changes.coming -= bytes.coming;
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

    m_targetBytes -= item.targetBytes();

    item.changing = true;
    item.targetLevels = static_cast<uint8_t>(levels);
    item.targetTimes = levels < item.residentLevels ? item.residentTimes : uint8_t { 1 };

    m_targetBytes += item.targetBytes();

    countChange(item);

    m_idle = false;
    assets.change(index, levels);
  }

  ResidencyStatistics ResidencyPlanner::update(const Memory& memory,
                                               const bool decide,
                                               Assets& assets)
  {
    m_memory = memory;
    m_statistics.refined = 0;
    m_statistics.shrunk = 0;
    m_statistics.refineBytes = 0;

    ++m_updates;
    m_settlingBytes[m_updates % s_settleFrames] = 0;
    m_frame += decide ? 1 : 0;

    followChanges(assets);

    const bool crowded = settledBytes() > residencyMarks(memory.budgetBytes).high;

    m_idle = m_idle && !crowded;

    if (decide && !m_items.empty())
    {
      look(crowded, assets);
    }

    return m_statistics;
  }

  void ResidencyPlanner::look(const bool crowded,
                              Assets& assets)
  {
    visitAlerted(assets);

    if (!m_idle || m_frame % s_idleInterval == 0)
    {
      sweep(crowded, assets);
    }

    if (!isShort())
    {
      refine(assets);
    }
  }

  bool ResidencyPlanner::isUrgent(const bool crowded) const
  {
    return crowded || m_shedding || m_starvedBytes > 0 || m_lagging || m_sweep.lagging;
  }

  void ResidencyPlanner::sweep(const bool crowded,
                               Assets& assets)
  {
    const auto count = static_cast<uint32_t>(m_items.size());

    m_sweep.next = std::min(m_sweep.next, count);
    // What is not converted may be too much though all would fit converted
    m_sweep.counted = m_sweep.next == 0 ? m_withheld > 0 || crowded || !fitsWhole() : m_sweep.counted;

    const uint32_t end = std::min(m_sweep.next + (isUrgent(crowded) ? s_urgentSlice : s_slice), count);

    while (m_sweep.next < end)
    {
      visit(m_sweep.next++, assets);
    }

    if (end == count)
    {
      finishSweep(assets);
    }
  }

  void ResidencyPlanner::visitAlerted(Assets& assets)
  {
    const std::span<const uint32_t> alerted = m_alerts.first(s_urgentSlice);

    for (const uint32_t index : alerted)
    {
      Item& item = m_items[index];

      // Those that change were looked at already
      const ResidencySample sample = item.gone || item.changing ? ResidencySample { .gone = true } : assets.sample(index);

      if (!sample.gone)
      {
        item.demand.note(sample.demandedLevels, sample.seen, m_frame);
        addRefine(index);
      }
    }

    m_alerts.removeFirst(alerted.size());
  }

  bool ResidencyPlanner::isShort() const
  {
    return m_withheld > 0 || m_shedding || m_starvedBytes + m_starvedExtraBytes + m_starvedPeakBytes > 0;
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

      uncountChange(item);

      if (sample.gone)
      {
        forget(index);

        return true;
      }

      followChange(item, sample);

      if (sample.changing)
      {
        countChange(item);

        return false;
      }

      endChange(item, sample);

      // The next level of several, or what was asked of it meanwhile
      addRefine(index);

      return true;
    });
  }

  void ResidencyPlanner::followChange(Item& item,
                                      const ResidencySample& sample)
  {
    if (sample.residentLevels == item.residentLevels && sample.residentTimes == item.residentTimes)
    {
      // Less is new than before when what was made is given up
      settle(excess(item.changeBytes, sample.changeBytes));
    }
    else
    {
      const uint64_t before = item.residentBytes();
      const uint64_t after = item.size.bytesOf(sample.residentLevels) * sample.residentTimes;

      // With what was only there to make the new
      settle(before + excess(item.changeBytes, sample.changeBytes + after));
      m_residentBytes = m_residentBytes - before + after;
    }

    const bool gains = sample.residentLevels > item.residentLevels;

    item.refinedFrame = gains ? m_frame : item.refinedFrame;

    // Either took the source
    if (gains || sample.residentTimes < item.residentTimes)
    {
      forgetFailures(item);
    }

    item.residentLevels = static_cast<uint8_t>(sample.residentLevels);
    item.residentTimes = sample.residentTimes;
    item.changeBytes = sample.changeBytes;
  }

  void ResidencyPlanner::endChange(Item& item,
                                   const ResidencySample& sample)
  {
    item.stuck = sample.failure == ResidencySample::Failure::source && item.targetLevels < item.residentLevels;

    // Another than what was asked for when it failed
    m_targetBytes = m_targetBytes - item.targetBytes() + item.residentBytes();

    item.changing = false;
    item.targetLevels = item.residentLevels;
    item.targetTimes = item.residentTimes;

    if (sample.failure != ResidencySample::Failure::none)
    {
      waitToRetry(item, sample.failure);
    }
    else if (item.residentTimes > 1 && !item.unreadable)
    {
      // It has fewer levels, for which there may be the memory that was missing
      item.retryUpdate = 0;
    }
  }

  void ResidencyPlanner::waitToRetry(Item& item,
                                     const ResidencySample::Failure failure) const
  {
    item.unreadable = failure == ResidencySample::Failure::source;
    item.failures = std::max(item.failures, item.unreadable ? s_sourceRetryDoublings : uint8_t { 0 });

    const uint64_t delay = s_refineRetryFrames << std::min<uint32_t>(item.failures, 8);

    item.retryUpdate = m_updates + std::min(delay, s_longestRetryFrames);
    item.failures = static_cast<uint8_t>(std::min(item.failures + 1, 8));
  }

  void ResidencyPlanner::forgetFailures(Item& item)
  {
    item.unreadable = false;
    item.stuck = false;
    item.failures = 0;
    item.retryUpdate = 0;
  }

  ResidencySize ResidencyPlanner::reachableSize(const Item& item)
  {
    ResidencySize size = item.size;

    // More levels would come converted, which failed lately
    if (item.unreadable || (item.residentTimes > 1 && item.failures > 0))
    {
      size.maxLevels = std::max(std::min(size.maxLevels, item.targetLevels), size.floorLevels);
    }

    return size;
  }

  uint32_t ResidencyPlanner::leastLevels(const Item& item)
  {
    if (item.stuck)
    {
      return item.residentLevels;
    }

    return item.control == ResidencyControl::pinned ? item.targetLevels : 0;
  }

  void ResidencyPlanner::settle(const uint64_t bytes)
  {
    m_settlingBytes[m_updates % s_settleFrames] += bytes;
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

    addToTotals(item);

    if (!isManaged(item))
    {
      return;
    }

    m_sweep.reduced += item.targetLevels < item.size.maxLevels ? 1 : 0;

    const uint32_t lacking = shortfall(item);

    m_sweep.belowDemand += lacking > 0 ? 1 : 0;
    m_sweep.worstShortfall = std::max(m_sweep.worstShortfall, lacking);

    addShrink(index);
    addRefine(index);
  }

  void ResidencyPlanner::addToTotals(const Item& item)
  {
    const uint64_t toConvert = bytesToConvert(item);

    m_sweep.toConvert += toConvert;

    if (!isManaged(item))
    {
      m_sweep.totals.addFixed(item.targetBytes() - toConvert);
    }
    else if (m_sweep.counted)
    {
      m_sweep.totals.add(reachableSize(item), item.demand, leastLevels(item), unconvertedLevels(item));
    }
  }

  void ResidencyPlanner::addShrink(const uint32_t index)
  {
    const Item& item = m_items[index];
    const uint32_t goal = residencyGoal(item.size, item.demand, m_withheld);

    if (item.residentLevels > goal && mayShrink(item))
    {
      m_sweep.shrinks.add({
        .index = index,
        .levels = item.residentLevels - goal,
        .demandFrame = item.demand.levelsFrame
      });
    }
  }

  void ResidencyPlanner::addRefine(const uint32_t index)
  {
    const Item& item = m_items[index];

    if (item.residentLevels >= item.size.maxLevels)
    {
      return;
    }

    const uint32_t goal = residencyGoal(item.size, item.demand, m_withheld);
    const bool lacks = shortfall(item) > 0;

    if ((!lacks && item.residentLevels >= goal) || !mayRefine(item))
    {
      return;
    }

    const bool extra = item.residentLevels >= goal;

    m_sweep.lagging = m_sweep.lagging || !extra;
    m_refines.add({
      .index = index,
      .levels = (extra ? item.demand.levels : goal) - item.residentLevels,
      .extra = extra,
      .visible = lacks,
      .seen = item.demand.seen
    });
  }

  uint32_t ResidencyPlanner::shortfall(const Item& item)
  {
    const uint32_t wanted = item.demand.seen ? std::min(item.demand.levels, item.size.maxLevels) : 0;

    return wanted - std::min<uint32_t>(wanted, item.residentLevels);
  }

  bool ResidencyPlanner::isManaged(const Item& item)
  {
    return item.control != ResidencyControl::application;
  }

  bool ResidencyPlanner::mayShrink(const Item& item) const
  {
    return item.control == ResidencyControl::automatic && !item.gone && !item.changing &&
           !isStuck(item) &&
           (item.refinedFrame == 0 || m_frame >= item.refinedFrame + s_refinedDwellFrames);
  }

  bool ResidencyPlanner::mayRefine(const Item& item) const
  {
    // What nothing has drawn yet has what it came with
    return isManaged(item) && !item.gone && !item.changing && !item.demand.fresh && m_updates >= item.retryUpdate;
  }

  void ResidencyPlanner::finishSweep(Assets& assets)
  {
    const ResidencyMarks marks = residencyMarks(m_memory.budgetBytes);

    const bool counted = m_sweep.counted;

    if (counted)
    {
      updateWithheld(marks);
    }

    shrink(marks, assets);
    refine(assets);

    m_statistics.belowDemand = m_sweep.belowDemand;
    m_statistics.worstShortfall = m_sweep.worstShortfall;
    m_statistics.withheldLevels = m_withheld;

    // Room that went since the sweep began is what the next one counts for
    m_idle = m_sweep.reduced == 0 && m_underWay.empty() && !m_shedding && m_withheld == 0 && (counted || fitsWhole());
    m_lagging = m_sweep.lagging || m_statistics.refined > 0;
    m_sweep = {};
  }

  bool ResidencyPlanner::fitsWhole() const
  {
    return otherBytes() + m_fullBytes <= residencyMarks(m_memory.budgetBytes).refine;
  }

  void ResidencyPlanner::updateWithheld(const ResidencyMarks& marks)
  {
    const uint64_t others = otherBytes();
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
    // Conversions come first, as they take nothing that shows. What shows with levels missing does not wait for them.
    const uint64_t settled = settledBytes();
    const uint64_t expected = excess(settled, m_sweep.toConvert);

    m_shedding = expected > marks.high || (m_shedding && expected > marks.low);

    const bool any = shrinkBy(std::max({ m_shedding ? excess(expected, marks.low) : 0,
                                         missing(m_starvedBytes, settled, marks.refine),
                                         missing(m_starvedPeakBytes, peakBytes(), m_memory.budgetBytes) }), 0, assets);

    // Nobody has anything to spare. Whoever has some later keeps it until use is above the high mark again.
    m_shedding = m_shedding && (any || !m_underWay.empty() || expected > marks.high);

    // Those with two levels more than others that lack one share them
    if (!any)
    {
      shrinkBy(missing(m_starvedExtraBytes, settled, marks.refine), 1, assets);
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

      bytes -= std::min(bytes, item.residentBytes() - item.size.bytesOf(goal) * item.residentTimes);

      startChange(candidate.index, goal, assets);
      ++m_statistics.shrunk;
      any = true;
    }

    return any;
  }

  void ResidencyPlanner::refine(Assets& assets)
  {
    m_starvedBytes = 0;
    m_starvedExtraBytes = 0;
    m_starvedPeakBytes = 0;

    for (const ResidencyCandidate& candidate : m_refines)
    {
      const Item& item = m_items[candidate.index];
      const uint32_t goal = refineGoal(candidate);

      if (item.residentLevels >= goal || !mayRefine(item))
      {
        continue;
      }

      const uint64_t whole = item.size.bytesOf(goal);
      // None for what takes less converted than its fewer levels do now
      const uint64_t bytes = excess(whole, item.residentBytes());

      if (isStarved(bytes))
      {
        (candidate.extra ? m_starvedExtraBytes : m_starvedBytes) += bytes;
        continue;
      }

      if (m_underWay.size() >= s_maxUnderWay)
      {
        break;
      }

      if (!fitsUnderWay(bytes, candidate.visible) || !fitsNow(bytes, whole))
      {
        continue;
      }

      startChange(candidate.index, goal, assets);
      ++m_statistics.refined;
      m_statistics.refineBytes += bytes;
    }

    m_refines.clear();
  }

  bool ResidencyPlanner::isStarved(const uint64_t bytes) const
  {
    // Those after the first wait too, or small ones would keep taking the room it needs
    return bytes > 0 && (m_starvedBytes + m_starvedExtraBytes > 0 || !fitsBudget(bytes));
  }

  uint32_t ResidencyPlanner::refineGoal(const ResidencyCandidate& candidate) const
  {
    const Item& item = m_items[candidate.index];
    const uint32_t goal = residencyGoal(item.size, item.demand, m_withheld) + (candidate.extra ? 1 : 0);

    return refineStep(item.residentLevels, std::min<uint32_t>(goal, item.size.maxLevels));
  }

  bool ResidencyPlanner::fitsNow(const uint64_t bytes,
                                 const uint64_t whole)
  {
    // What was replaced may be gone already, and still counts here
    const uint64_t settling = settlingBytes();

    if (fitsBeside(whole) && fitsBudget(bytes, settling))
    {
      return true;
    }

    // While others change or go there is less room than there will be
    if (m_underWay.empty() && settling == 0)
    {
      m_starvedPeakBytes = std::max(m_starvedPeakBytes, whole);
    }

    return false;
  }

  bool ResidencyPlanner::fitsBudget(const uint64_t bytes,
                                    const uint64_t others) const
  {
    return bytes == 0 || settledBytes() + others + bytes <= residencyMarks(m_memory.budgetBytes).refine;
  }

  bool ResidencyPlanner::fitsUnderWay(const uint64_t bytes,
                                      const bool visible) const
  {
    const uint64_t limit = visible ? s_maxRefineBytes : s_maxRefineBytes / 2;

    // What is larger than the limit goes alone. What is small does not wait for what is large.
    return m_changes.gained == 0 || m_changes.gained + bytes <= limit ||
           (bytes <= s_smallRefineBytes && m_changes.gained <= 2 * limit);
  }

  bool ResidencyPlanner::fitsBeside(const uint64_t bytes) const
  {
    return peakBytes() + bytes <= m_memory.budgetBytes;
  }

  bool ResidencyPlanner::fitsConversion(const uint64_t bytes) const
  {
    // For a moment it takes what the asset takes converted, no more than losing a single level would
    const uint64_t beside = m_changes.allocated + m_changes.coming;
    const bool pastBudget = m_memory.usedBytes > m_memory.budgetBytes;
    // Several would hold up what shows with levels missing
    const bool several = pastBudget && m_statistics.belowDemand == 0;

    return fitsBeside(bytes) || beside + (pastBudget ? 0 : settlingBytes()) == 0 ||
           (several && beside + bytes <= s_maxBytesPastBudget);
  }

  void ResidencyPlanner::forget(const uint32_t index)
  {
    const Item& item = m_items[index];

    m_residentBytes -= item.residentBytes();
    m_targetBytes -= item.targetBytes();
    m_fullBytes -= item.size.bytes;
    settle(item.residentBytes() + item.changeBytes);

    m_items[index] = {};
    m_items[index].gone = true;
    m_freeIndices.push_back(index);
  }

} // namespace vke
