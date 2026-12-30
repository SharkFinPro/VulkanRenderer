#ifndef VKE_RESIDENCYPOLICY_H
#define VKE_RESIDENCYPOLICY_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

// The rules of what the GPU holds of an asset that comes in levels, each a multiple of the one before: how many levels
// it should have, and who gains and loses first. Engine independent, and knows neither textures nor models: checked by
// the textureResidency headless test.

namespace vke {

  // Parts of the budget. Above the first the manager takes levels away, until use is below the last. Levels are only
  // added up to the one between, so adding never starts taking.
  inline constexpr uint64_t s_residencyHighPercent = 90;
  inline constexpr uint64_t s_residencyRefinePercent = 85;
  inline constexpr uint64_t s_residencyLowPercent = 80;

  // How long the finest demand counts after it is gone, so that an object that comes and goes changes nothing
  inline constexpr uint64_t s_demandHoldFrames = 60;

  // How long an asset keeps levels it gained, whatever is asked of it
  inline constexpr uint64_t s_refinedDwellFrames = 120;

  // How long the levels that every asset goes without stay as they are before they become fewer. Fewer let assets grow,
  // which they keep for as long as the dwell above, so one that was wrong could not be put right any sooner. More take
  // effect at once.
  inline constexpr uint64_t s_withheldDwellFrames = 120;

  // How long what was preloaded counts as demanded before anything draws it
  inline constexpr uint64_t s_preloadHoldFrames = 600;

  // After this many frames an asset that got no memory asks again, twice as many each time, up to the second
  inline constexpr uint64_t s_refineRetryFrames = 60;
  inline constexpr uint64_t s_longestRetryFrames = 3840;

  // How often that is doubled for the first failure of a source that cannot be read: one that is locked for a moment, or
  // on a network that drops out, comes back, and one that is gone should not be looked for all the time
  inline constexpr uint8_t s_sourceRetryDoublings = 4;

  // More than any asset has
  inline constexpr uint32_t s_maxWithheldLevels = 18;

  // Who decides how many levels an asset has
  enum class ResidencyControl : uint8_t {
    // The manager, by what is drawn and the budget
    automatic,
    // It never loses any, and gains them like the others
    pinned,
    // The application, which asked for a number of them. The manager leaves it alone.
    application
  };

  struct ResidencyMarks {
    uint64_t high = 0;
    uint64_t refine = 0;
    uint64_t low = 0;
  };

  [[nodiscard]] constexpr ResidencyMarks residencyMarks(const uint64_t budgetBytes)
  {
    return {
      .high = budgetBytes / 100 * s_residencyHighPercent,
      .refine = budgetBytes / 100 * s_residencyRefinePercent,
      .low = budgetBytes / 100 * s_residencyLowPercent
    };
  }

  // What counts of the memory in use. Of usedBytes, spareBytes are free but only for more such assets, so they are none
  // of what others use. All of them up to a tenth of the budget: use itself stays within it, and where more is spare
  // some has to be given back, by blocks that empty as assets lose levels.
  [[nodiscard]] constexpr uint64_t residencyUsedBytes(const uint64_t usedBytes,
                                                      const uint64_t spareBytes,
                                                      const uint64_t budgetBytes)
  {
    return usedBytes - std::min({ usedBytes, spareBytes, budgetBytes / 10 });
  }

  // How much an asset takes at a number of levels, counted from the coarsest
  struct ResidencySize {
    // Of all its levels, as they are once converted (ResidencySample::residentTimes)
    uint64_t bytes = 0;
    uint8_t levels = 0;
    // The most it may have, which says nothing of what it has
    uint8_t maxLevels = 0;
    // The fewest
    uint8_t floorLevels = 0;
    // Each level is 2^stepShift times as large as the one before: 2 for the mip levels of a texture
    uint8_t stepShift = 2;
    // How many of the levels withheld from others it keeps, once all go without the one ahead of demand
    uint8_t spared = 0;
    // What it takes at each number of levels from 0 to levels, for one whose levels have no fixed step; null for the
    // others. The owner of the asset keeps it for as long as the asset is planned for.
    const uint64_t* bytesByLevels = nullptr;

    // Near enough for a budget: exact while every level is that much larger than the rest
    [[nodiscard]] constexpr uint64_t bytesOf(const uint32_t count) const
    {
      if (bytesByLevels != nullptr)
      {
        return bytesByLevels[std::min<uint32_t>(count, levels)];
      }

      return count >= levels ? bytes : bytes >> std::min(stepShift * (levels - count), 63u);
    }
  };

  // The finest level asked for lately. A finer demand counts at once and a coarser one only after a while.
  struct HeldDemand {
    // Counted from the coarsest, 0 for none
    uint8_t levels = 0;
    bool seen = false;
    // Whether nothing has asked yet, in which case levels is what the asset came with
    bool fresh = true;
    // What was preloaded, and until when it counts as drawn in a view whatever is; 0 for none
    uint8_t reservedLevels = 0;
    uint64_t reservedUntil = 0;
    uint64_t levelsFrame = 0;
    uint64_t seenFrame = 0;

    void note(const uint32_t demanded,
              const bool inView,
              const uint64_t frame)
    {
      reservedLevels = frame > reservedUntil ? uint8_t { 0 } : reservedLevels;

      if (inView)
      {
        seen = true;
        seenFrame = frame;
      }
      else if (frame > seenFrame + s_demandHoldFrames)
      {
        seen = false;
      }

      // The first demand says more than the lack of one before it
      const bool finer = demanded > 0 && (fresh || demanded >= levels);

      if (finer || frame > levelsFrame + s_demandHoldFrames)
      {
        levels = std::max(static_cast<uint8_t>(demanded), reservedLevels);
        levelsFrame = frame;
        fresh = false;
      }
    }

    // As if count levels were asked for in every frame from now on for s_preloadHoldFrames, whatever is. Of two such
    // calls the more levels count until the end of the later one.
    void reserve(const uint32_t count,
                 const uint64_t frame)
    {
      reservedLevels = std::max(static_cast<uint8_t>(count), reservedLevels);
      reservedUntil = frame + s_preloadHoldFrames;

      if (fresh || reservedLevels >= levels)
      {
        levels = reservedLevels;
        levelsFrame = frame;
        fresh = false;
      }
    }
  };

  // How many levels an asset should have: one more than demanded, so that a camera that comes nearer finds it there,
  // and the floor for what nothing asks for. withheld levels fewer where the budget does not hold all of that, and one
  // fewer still for what no view shows.
  [[nodiscard]] constexpr uint32_t residencyGoal(const ResidencySize& size,
                                                 const HeldDemand& demand,
                                                 const uint32_t withheld)
  {
    if (demand.levels == 0)
    {
      return size.floorLevels;
    }

    const uint32_t ahead = demand.levels + 1u;
    const bool shown = demand.seen || demand.reservedLevels > 0;
    // The first level withheld is the one ahead, which nobody sees go
    const uint32_t shared = withheld > 1 ? std::max(withheld - std::min<uint32_t>(size.spared, withheld), 1u) : withheld;
    const uint32_t without = shared > 0 && !shown ? shared + 1 : shared;

    return std::clamp<uint32_t>(ahead - std::min(ahead, without), size.floorLevels, size.maxLevels);
  }

  // What an asset holds that is not converted, and stays so for now. Its other levels would come converted.
  struct UnconvertedLevels {
    // From the coarsest, 0 for none
    uint32_t count = 0;
    // As ResidencySample::residentTimes
    uint32_t times = 1;
  };

  // How many levels to ask for on the way to a goal. Most of the bytes are the last level's, so an asset that lacks
  // several gets the others first, which are there much sooner.
  [[nodiscard]] constexpr uint32_t refineStep(const uint32_t residentLevels,
                                              const uint32_t goal)
  {
    return goal > residentLevels + 2 ? goal - 1 : goal;
  }

  // What all assets together take at their goals, by the number of levels withheld
  class ResidencyTotals {
  public:
    void add(const ResidencySize& size,
             const HeldDemand& demand,
             const uint32_t atLeast,
             const UnconvertedLevels& unconverted = {})
    {
      for (uint32_t withheld = 0; withheld < m_bytes.size(); ++withheld)
      {
        const uint32_t levels = std::max(residencyGoal(size, demand, withheld), atLeast);
        // Counted for more levels too, though they replace it, or withholding those would seem to free nothing
        const uint64_t extra = size.bytesOf(std::min(levels, unconverted.count)) * (unconverted.times - 1);

        m_bytes[withheld] += size.bytesOf(levels) + extra;
      }
    }

    void addFixed(const uint64_t bytes)
    {
      m_fixed += bytes;
    }

    [[nodiscard]] uint64_t at(const uint32_t withheld) const
    {
      return m_bytes[std::min(withheld, s_maxWithheldLevels)] + m_fixed;
    }

  private:
    std::array<uint64_t, s_maxWithheldLevels + 1> m_bytes {};
    uint64_t m_fixed = 0;
  };

  // The fewest levels to withhold from all for them to fit in room. Where nothing makes them fit, the fewest that leave
  // each with no more than its floor: more would change nothing now and take longer to undo.
  [[nodiscard]] inline uint32_t fewestWithheldLevels(const ResidencyTotals& totals,
                                                     const uint64_t room)
  {
    const uint64_t enough = std::max(room, totals.at(s_maxWithheldLevels));
    uint32_t withheld = 0;

    while (totals.at(withheld) > enough)
    {
      ++withheld;
    }

    return withheld;
  }

  // The number of levels to withhold after withheld. More at once when they do not fit in most, and fewer only when that
  // fits in least, which is smaller, and mayLower: then as few as fit, however many less that is.
  [[nodiscard]] inline uint32_t nextWithheldLevels(const ResidencyTotals& totals,
                                                   const uint32_t withheld,
                                                   const uint64_t most,
                                                   const uint64_t least,
                                                   const bool mayLower)
  {
    const uint32_t needed = fewestWithheldLevels(totals, most);

    if (needed > withheld || !mayLower)
    {
      return std::max(needed, withheld);
    }

    return std::min(fewestWithheldLevels(totals, least), withheld);
  }

  // An asset that should gain or lose levels
  struct ResidencyCandidate {
    uint32_t index = 0;
    // How far it is from its goal, or from what it is demanded with for one that is extra
    uint32_t levels = 0;
    // It is at its goal, but what is left of the budget may hold a level more
    bool extra = false;
    // It lacks a level that a view shows
    bool visible = false;
    bool seen = false;
    uint64_t demandFrame = 0;
  };

  // The one that has the most to spare first, and of equals the one that was needed last the longest ago
  struct ShrinksBefore {
    [[nodiscard]] constexpr bool operator()(const ResidencyCandidate& a,
                                            const ResidencyCandidate& b) const
    {
      return a.levels != b.levels ? a.levels > b.levels : a.demandFrame < b.demandFrame;
    }
  };

  // Goals before what is left, what shows before the rest, then the one that lacks the most
  struct RefinesBefore {
    [[nodiscard]] constexpr bool operator()(const ResidencyCandidate& a,
                                            const ResidencyCandidate& b) const
    {
      if (a.extra != b.extra)
      {
        return b.extra;
      }

      if (a.visible != b.visible)
      {
        return a.visible;
      }

      return a.levels != b.levels ? a.levels > b.levels : a.seen && !b.seen;
    }
  };

  // The first few of many by an order, in that order, each at most once
  template <typename Before, size_t Capacity>
  class FirstCandidates {
  public:
    void add(const ResidencyCandidate& candidate)
    {
      constexpr Before before;

      remove(candidate.index);

      if (m_count == Capacity && !before(candidate, m_candidates[Capacity - 1]))
      {
        return;
      }

      size_t place = m_count < Capacity ? m_count++ : Capacity - 1;

      for (; place > 0 && before(candidate, m_candidates[place - 1]); --place)
      {
        m_candidates[place] = m_candidates[place - 1];
      }

      m_candidates[place] = candidate;
    }

    void clear()
    {
      m_count = 0;
    }

    [[nodiscard]] const ResidencyCandidate* begin() const
    {
      return m_candidates.data();
    }

    [[nodiscard]] const ResidencyCandidate* end() const
    {
      return m_candidates.data() + m_count;
    }

  private:
    std::array<ResidencyCandidate, Capacity> m_candidates {};
    size_t m_count = 0;

    void remove(const uint32_t index)
    {
      const auto first = m_candidates.begin();
      const auto last = first + static_cast<std::ptrdiff_t>(m_count);

      m_count = static_cast<size_t>(std::remove_if(first, last, [index](const ResidencyCandidate& candidate) {
        return candidate.index == index;
      }) - first);
    }
  };

  // The most bytes an asset loaded now may take: what is left up to the high mark, and past it a sixteenth of what is
  // left of the budget. So a scene that does not fit still loads, each asset past the mark coarser than those before.
  // Only what is loaded whatever this says, the floors, can pass the budget.
  [[nodiscard]] constexpr uint64_t residencyLoadBytes(const uint64_t usedBytes,
                                                      const uint64_t budgetBytes)
  {
    const uint64_t high = residencyMarks(budgetBytes).high;

    return std::max(high - std::min(usedBytes, high), (budgetBytes - std::min(usedBytes, budgetBytes)) / 16);
  }

  // The same for what takes several times as much until it is converted, in the background: what fits in half of the
  // budget, so that the other half has room for the converted ones beside it. Past that little enough for many, but
  // enough to tell what it is until its finer levels come converted.
  [[nodiscard]] constexpr uint64_t residencyInterimBytes(const uint64_t usedBytes,
                                                         const uint64_t budgetBytes)
  {
    const uint64_t half = budgetBytes / 2;

    return std::max(half - std::min(usedBytes, half), (budgetBytes - std::min(usedBytes, budgetBytes)) / 1024);
  }

} // namespace vke

#endif //VKE_RESIDENCYPOLICY_H
