#ifndef VKE_RESIDENCYPLANNER_H
#define VKE_RESIDENCYPLANNER_H

#include "ResidencyPolicy.h"
#include "ResidencyStatistics.h"
#include "utilities/DemandAlerts.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace vke {

  // How an asset stands, as its owner sees it
  struct ResidencySample {
    enum class Failure : uint8_t {
      none,
      // Worth asking again later
      memory,
      // What it is made from cannot be read
      source
    };

    // It is no longer there; the rest means nothing
    bool gone = false;
    bool changing = false;
    // How the last change ended
    Failure failure = Failure::none;
    uint32_t residentLevels = 0;
    // What the change under way has allocated beside what is resident, which stays until it is done
    uint64_t changeBytes = 0;
    // What was asked of it since the last sample, 0 for nothing
    uint32_t demandedLevels = 0;
    bool seen = false;
    // How many times its ResidencySize what is resident takes: 1 but for what is not converted yet
    uint8_t residentTimes = 1;
  };

  // Decides, once per frame, which assets gain and lose levels, so that what is drawn has the levels it shows and all
  // of them stay within the memory budget. It goes over a slice of them each frame, and at once to those whose draws ask
  // for more than it knew. While there is memory, what lacks levels gains them in the frame that finds it. While there is
  // not, it acts when it has seen all, so that they share. Knows the assets only by index; whoever owns them samples them
  // and carries the changes out. Engine independent: checked by the textureResidency headless test. The rules are in
  // ResidencyPolicy.h.
  class ResidencyPlanner {
  public:
    // How a change that was waited for ended
    struct ChangedNow {
      // As many as before where it cannot be done
      uint32_t levels = 0;
      // What it is made from cannot be read, so asking again soon is of no use
      bool lost = false;
      // As ResidencySample's
      uint8_t residentTimes = 1;
    };

    class Assets {
    public:
      virtual ~Assets() = default;

      // Takes the demand noted since the last sample. From then on, more of it than knownLevels says or this returns
      // should be added to getAlerts, once.
      [[nodiscard]] virtual ResidencySample sample(uint32_t index) = 0;

      // Has the asset hold the coarsest levels levels some frames from now, whatever it was asked for before. Converted,
      // unless they are fewer than it has.
      virtual void change(uint32_t index,
                          uint32_t levels) = 0;

      // The same before it returns, for no more levels than it has: what it held is free by then. Ends a change under
      // way, also for as many. It may have fewer than asked for then, where there was no memory for the new ones.
      virtual ChangedNow changeNow(uint32_t index,
                                   uint32_t levels) = 0;
    };

    struct Memory {
      uint64_t usedBytes = 0;
      uint64_t budgetBytes = 0;
      // What is free of usedBytes, for these assets only (residencyUsedBytes)
      uint64_t spareBytes = 0;
    };

    struct Item {
      ResidencySize size;
      ResidencyControl control = ResidencyControl::automatic;
      HeldDemand demand;
      uint8_t residentLevels = 0;
      // What it was asked to hold; residentLevels when no change is under way
      uint8_t targetLevels = 0;
      // What they take, in times of the size (ResidencySample::residentTimes)
      uint8_t residentTimes = 1;
      uint8_t targetTimes = 1;
      bool gone = false;
      bool changing = false;
      // Of the last sample
      uint64_t changeBytes = 0;
      // Its source could not be read when it last should have gained levels. It may still lose some, and tries again.
      bool unreadable = false;
      // It could not even lose some without its source, so it counts with all it has
      bool stuck = false;
      // In a row, each of which doubles the wait until retryUpdate. Until one succeeds it counts as it is, unconverted.
      uint8_t failures = 0;
      // The last time it gained levels, 0 for never
      uint64_t refinedFrame = 0;
      // By the count of updates, as time passes for a failure whether demand is known or not
      uint64_t retryUpdate = 0;

      [[nodiscard]] uint64_t residentBytes() const
      {
        return size.bytesOf(residentLevels) * residentTimes;
      }

      [[nodiscard]] uint64_t targetBytes() const
      {
        return size.bytesOf(targetLevels) * targetTimes;
      }
    };

    // The index is another asset's once a sample says this one is gone
    [[nodiscard]] uint32_t add(const ResidencySize& size,
                               uint32_t residentLevels,
                               uint8_t residentTimes = 1);

    [[nodiscard]] const Item& getItem(uint32_t index) const;

    [[nodiscard]] uint32_t getItemCount() const;

    // How many levels an asset has or is known to be asked for. The most when it may have no more.
    [[nodiscard]] uint32_t knownLevels(uint32_t index) const;

    // For whoever notes demand, with room for every asset
    [[nodiscard]] DemandAlerts& getAlerts();

    // Changes the most levels an asset may have. It keeps what it has until it is asked for fewer.
    void setMaxLevels(uint32_t index,
                      uint32_t maxLevels);

    // The same for the fewest
    void setFloorLevels(uint32_t index,
                        uint32_t floorLevels);

    void setControl(uint32_t index,
                    ResidencyControl control);

    // The asset has other levels than it was added with, of which it holds residentLevels. What it needs is not known
    // then, so it counts as needing what it has until it is drawn. A preload counts for all. Returns false, having done
    // nothing, while a change is under way, whose bytes are counted by the size it began with.
    [[nodiscard]] bool setSize(uint32_t index,
                               const ResidencySize& size,
                               uint32_t residentLevels);

    // Asks for a change on someone else's behalf, which counts in the memory expected
    void requestLevels(uint32_t index,
                       uint32_t levels,
                       Assets& assets);

    // The same for an asset that should have levels before anything draws it. Returns false, having changed nothing, when
    // they do not fit in the budget. Else they count as drawn for a while, also when they are there already or more is
    // demanded now, and an asset the application had taken over is the planner's again.
    [[nodiscard]] bool preload(uint32_t index,
                               uint32_t levels,
                               const Memory& memory,
                               Assets& assets);

    // Has an asset that takes more than its size says be converted, with the levels it has, if there is room for that
    // beside what is under way: that of others which lack levels goes before it. Past the budget too, a few at a time,
    // as it gives back more than it takes. Returns whether the caller is to ask again, since a change may fail or lead
    // elsewhere: not for one that is converted, or holds so little that it is left to its next levels, which come
    // converted.
    bool convert(uint32_t index,
                 Assets& assets);

    // Takes levels away at once, between two updates, until there are bytes less or every asset it may take some from is
    // at its floor. All give way evenly, as if so many levels were withheld from them, whatever they gained lately;
    // what was never drawn counts as needed as it came. The next updates give back what turns out to be needed. Returns
    // the bytes it freed.
    uint64_t reclaim(uint64_t bytes,
                     Assets& assets);

    // Once per frame. Without decide, for a frame that says nothing about demand, it only follows the changes asked for
    // and no time passes for demand.
    ResidencyStatistics update(const Memory& memory,
                               bool decide,
                               Assets& assets);

    // Whether the next update looks at demand, so that nobody needs to note any for the others
    [[nodiscard]] bool wantsDemand() const;

  private:
    // While memory is comfortable and nothing goes without levels, there is nothing to decide. It then looks only this
    // often, for what was needed last to be known when that changes.
    static constexpr uint64_t s_idleInterval = 16;

    // Assets looked at per frame, the second while some lack levels or memory is short, and as many again that were
    // asked for more
    static constexpr uint32_t s_slice = 64;
    static constexpr uint32_t s_urgentSlice = 256;

    // Asked for at once, and under way
    static constexpr size_t s_maxRequests = 32;
    static constexpr size_t s_maxUnderWay = 128;

    // The most bytes to gain that are under way at once, half of it for levels no view shows yet. They are uploaded in
    // the order they were asked for, some megabytes a frame, so those asked for later wait for all of them. Small ones
    // go beside them, up to as much again.
    static constexpr uint64_t s_maxRefineBytes = 128ull * 1024 * 1024;
    static constexpr uint64_t s_smallRefineBytes = 4ull * 1024 * 1024;

    // New images of all changes at once with which a conversion may begin past the budget, unless it is the only one
    static constexpr uint64_t s_maxBytesPastBudget = 64ull * 1024 * 1024;

    // A conversion that saves less is not worth reading the source for: the floor of a texture that nothing draws
    static constexpr uint64_t s_leastConversionBytes = 32ull * 1024;

    // Frames from when an asset lost levels until their memory is certain to be back
    static constexpr size_t s_settleFrames = 8;

    std::vector<Item> m_items;
    std::vector<uint32_t> m_freeIndices;

    // Those that change
    std::vector<uint32_t> m_underWay;

    DemandAlerts m_alerts;

    // Those that said something of demand, and all
    uint64_t m_frame = 0;
    uint64_t m_updates = 0;
    Memory m_memory;

    // Of all assets: what they hold, and what they will once their changes are done
    uint64_t m_residentBytes = 0;
    uint64_t m_targetBytes = 0;

    // Of all levels of all assets, which no goal is above
    uint64_t m_fullBytes = 0;

    // Of the changes under way, each of which makes something new beside what the asset holds until it is done
    struct UnderWay {
      // To upload
      uint64_t gained = 0;
      // What is new and in use already, and what is not yet
      uint64_t allocated = 0;
      uint64_t coming = 0;
    };

    UnderWay m_changes;

    // What changes that ended replaced, by update
    std::array<uint64_t, s_settleFrames> m_settlingBytes {};

    bool m_idle = false;
    // The last sweep found some that lacked levels and could have asked for them, or had some gain levels
    bool m_lagging = false;
    // Takes levels away until use is below the low mark, having been above the high one
    bool m_shedding = false;
    // What could not be added for lack of room, up to the goals and beyond them, and what lacked the room to be made
    // beside what it replaces
    uint64_t m_starvedBytes = 0;
    uint64_t m_starvedExtraBytes = 0;
    uint64_t m_starvedPeakBytes = 0;
    uint32_t m_withheld = 0;
    uint64_t m_withheldFrame = 0;

    struct Sweep {
      uint32_t next = 0;
      // Whether the totals are of use: not while all levels of all assets fit
      bool counted = false;
      ResidencyTotals totals;
      // What conversions that did not begin yet will give back
      uint64_t toConvert = 0;
      uint32_t reduced = 0;
      uint32_t belowDemand = 0;
      uint32_t worstShortfall = 0;
      bool lagging = false;
      FirstCandidates<ShrinksBefore, s_maxRequests> shrinks;
    };

    Sweep m_sweep;

    // Since the last time some were refined
    FirstCandidates<RefinesBefore, s_maxRequests> m_refines;

    ResidencyStatistics m_statistics;

    // What the process uses beside these assets and what their changes leave behind
    [[nodiscard]] uint64_t otherBytes() const;

    // What use will come to when the changes under way are done and what they replaced is gone
    [[nodiscard]] uint64_t settledBytes() const;

    // The most it can come to until then, when all that is new is there and nothing old has gone
    [[nodiscard]] uint64_t peakBytes() const;

    void startChange(uint32_t index,
                     uint32_t levels,
                     Assets& assets);

    // Adds the item's change to those under way, or takes it out
    void countChange(const Item& item);
    void uncountChange(const Item& item);

    [[nodiscard]] static UnderWay bytesUnderWay(const Item& item);

    void followChanges(Assets& assets);

    // Takes over what a changing asset holds now, which can change more than once on its way
    void followChange(Item& item,
                      const ResidencySample& sample);

    void endChange(Item& item,
                   const ResidencySample& sample);

    // Leaves those under way with what they hold, or with less where that is what they were asked for. Returns the bytes
    // freed.
    uint64_t endChangesNow(Assets& assets);

    // Returns the bytes freed
    uint64_t changeNow(uint32_t index,
                       uint32_t levels,
                       Assets& assets);

    struct Taken {
      uint64_t bytes = 0;
      // Some turned out to have lost their source, so the rest may have more to give
      bool lost = false;
    };

    // Takes levels away from all, for bytes in all
    Taken takeEvenly(uint64_t bytes,
                     Assets& assets);

    // Whether it cannot lose levels, and is not to be asked again yet
    [[nodiscard]] bool isStuck(const Item& item) const;

    // The levels an asset keeps when so many are withheld from all to free memory at once
    [[nodiscard]] uint32_t levelsKept(const Item& item,
                                      uint32_t withheld) const;

    // The fewest levels to withhold for that to free bytes, or the most
    [[nodiscard]] uint32_t withheldToFree(uint64_t bytes) const;

    // Sets when an asset asks again after a failure
    void waitToRetry(Item& item,
                     ResidencySample::Failure failure) const;

    // Has it ask again at once
    static void forgetFailures(Item& item);

    // What an asset can have for now, which for one that cannot be read is what it has
    [[nodiscard]] static ResidencySize reachableSize(const Item& item);

    // Whether it is to be converted with the levels it has
    [[nodiscard]] static bool isWorthConverting(const Item& item);

    // What it will give back by that, unless it is under way: nothing while there is no telling whether it succeeds
    [[nodiscard]] static uint64_t bytesToConvert(const Item& item);

    // What it holds that counts as it is
    [[nodiscard]] static UnconvertedLevels unconvertedLevels(const Item& item);

    // The fewest levels it can have for now
    [[nodiscard]] static uint32_t leastLevels(const Item& item);

    // What the device frees within the next frames
    void settle(uint64_t bytes);

    // Whether more is looked at in a frame than while all is well
    [[nodiscard]] bool isUrgent(bool crowded) const;

    // Looks at the next few assets, and decides after the last
    void sweep(bool crowded,
               Assets& assets);

    void visit(uint32_t index,
               Assets& assets);

    // Goes over some of the assets and acts on what it finds
    void look(bool crowded,
              Assets& assets);

    // Looks at those that were asked for more since they were looked at
    void visitAlerted(Assets& assets);

    // Adds it to what all take
    void addToTotals(const Item& item);

    void addShrink(uint32_t index);
    void addRefine(uint32_t index);

    // Whether there is not enough memory for all, so that who gets some is decided with all of them in sight
    [[nodiscard]] bool isShort() const;

    // How many levels that a view shows it lacks
    [[nodiscard]] static uint32_t shortfall(const Item& item);

    [[nodiscard]] static bool isManaged(const Item& item);

    [[nodiscard]] bool mayShrink(const Item& item) const;

    [[nodiscard]] bool mayRefine(const Item& item) const;

    void finishSweep(Assets& assets);

    // Whether all levels of all assets fit, so that none has to be withheld whatever is drawn
    [[nodiscard]] bool fitsWhole() const;

    void updateWithheld(const ResidencyMarks& marks);

    void shrink(const ResidencyMarks& marks,
                Assets& assets);

    // Takes levels above the goals away, all but the first above levels of each, until there are bytes less. Returns
    // whether there were any.
    bool shrinkBy(uint64_t bytes,
                  uint32_t above,
                  Assets& assets);

    void refine(Assets& assets);

    // Whether something that takes so much more has to wait for others to give memory back
    [[nodiscard]] bool isStarved(uint64_t bytes) const;

    // The levels to ask for now
    [[nodiscard]] uint32_t refineGoal(const ResidencyCandidate& candidate) const;

    // Whether what grows by bytes, and is whole then, has room already. If it never will, others have to make some.
    [[nodiscard]] bool fitsNow(uint64_t bytes,
                               uint64_t whole);

    // Whether what grows by bytes stays under the mark up to which levels are added. What takes no more than before does.
    [[nodiscard]] bool fitsBudget(uint64_t bytes,
                                  uint64_t others = 0) const;

    // Whether so many bytes can be asked for beside those under way
    [[nodiscard]] bool fitsUnderWay(uint64_t bytes,
                                    bool visible) const;

    // Whether something of so many bytes can be made beside all that is there, within the budget
    [[nodiscard]] bool fitsBeside(uint64_t bytes) const;

    // The same for what takes the place of something larger
    [[nodiscard]] bool fitsConversion(uint64_t bytes) const;

    // Of what changes that ended replaced
    [[nodiscard]] uint64_t settlingBytes() const;

    void forget(uint32_t index);
  };

} // namespace vke

#endif //VKE_RESIDENCYPLANNER_H
