#ifndef VKE_RESIDENCYPLANNER_H
#define VKE_RESIDENCYPLANNER_H

#include "ResidencyPolicy.h"
#include "ResidencyStatistics.h"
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
    // What was asked of it since the last sample, 0 for nothing
    uint32_t demandedLevels = 0;
    bool seen = false;
  };

  // Decides, once per frame, which assets gain and lose levels, so that what is drawn has the levels it shows and all
  // of them stay within the memory budget. It goes over a slice of them each frame and acts when it has seen all. Knows
  // the assets only by index; whoever owns them samples them and carries the changes out. Engine independent: checked
  // by the textureResidency headless test. The rules are in ResidencyPolicy.h.
  class ResidencyPlanner {
  public:
    class Assets {
    public:
      virtual ~Assets() = default;

      // Takes the demand noted since the last sample
      [[nodiscard]] virtual ResidencySample sample(uint32_t index) = 0;

      // Has the asset hold the coarsest levels levels some frames from now, whatever it was asked for before
      virtual void change(uint32_t index,
                          uint32_t levels) = 0;
    };

    struct Memory {
      uint64_t usedBytes = 0;
      uint64_t budgetBytes = 0;
    };

    struct Item {
      ResidencySize size;
      ResidencyControl control = ResidencyControl::automatic;
      HeldDemand demand;
      uint8_t residentLevels = 0;
      // What it was asked to hold; residentLevels when no change is under way
      uint8_t targetLevels = 0;
      bool gone = false;
      bool changing = false;
      // Its source cannot be read, so it keeps what it has
      bool stuck = false;
      uint8_t failures = 0;
      // The last time it gained levels, 0 for never
      uint64_t refinedFrame = 0;
      uint64_t retryFrame = 0;
    };

    // The index is another asset's once a sample says this one is gone
    [[nodiscard]] uint32_t add(const ResidencySize& size,
                               uint32_t residentLevels);

    [[nodiscard]] const Item& getItem(uint32_t index) const;

    [[nodiscard]] uint32_t getItemCount() const;

    // Changes the most levels an asset may have
    void setSize(uint32_t index,
                 const ResidencySize& size);

    void setControl(uint32_t index,
                    ResidencyControl control);

    // Asks for a change on someone else's behalf, which counts in the memory expected
    void requestLevels(uint32_t index,
                       uint32_t levels,
                       Assets& assets);

    // The same for more levels, but only when they fit in the budget; they then count as demanded for a while. Returns
    // whether they do or are there.
    [[nodiscard]] bool preload(uint32_t index,
                               uint32_t levels,
                               const Memory& memory,
                               Assets& assets);

    // Once per frame. Without decide, for a frame that says nothing about demand, it only follows the changes asked for
    // and no time passes.
    ResidencyStatistics update(const Memory& memory,
                               bool decide,
                               Assets& assets);

    // Whether the next update looks at demand, so that nobody needs to note any for the others
    [[nodiscard]] bool wantsDemand() const;

  private:
    // While memory is comfortable and nothing goes without levels, there is nothing to decide. It then looks only this
    // often, for what was needed last to be known when that changes.
    static constexpr uint64_t s_idleInterval = 16;

    // Assets looked at per frame, the second while there is something to do about memory
    static constexpr uint32_t s_slice = 64;
    static constexpr uint32_t s_urgentSlice = 256;

    // Asked for in one sweep, and under way at once
    static constexpr size_t s_maxRequests = 32;
    static constexpr size_t s_maxUnderWay = 48;

    // The most bytes to gain that are under way at once, half of it for levels no view shows yet. They are uploaded in
    // the order they were asked for, some megabytes a frame, so those asked for later wait for all of them.
    static constexpr uint64_t s_maxRefineBytes = 128ull * 1024 * 1024;
    static constexpr uint64_t s_smallRefineBytes = 4ull * 1024 * 1024;

    // Frames from when an asset lost levels until their memory is certain to be back
    static constexpr size_t s_settleFrames = 8;

    std::vector<Item> m_items;
    std::vector<uint32_t> m_freeIndices;

    // Those that change
    std::vector<uint32_t> m_underWay;

    uint64_t m_frame = 0;
    Memory m_memory;

    // What the changes under way will take and give back
    uint64_t m_growingBytes = 0;
    uint64_t m_shrinkingBytes = 0;
    // What those that ended gave back, by frame
    std::array<uint64_t, s_settleFrames> m_settlingBytes {};

    bool m_idle = false;
    // Takes levels away until use is below the low mark, having been above the high one
    bool m_shedding = false;
    // What could not be added for lack of room, up to the goals and beyond them
    uint64_t m_starvedBytes = 0;
    uint64_t m_starvedExtraBytes = 0;
    uint32_t m_withheld = 0;
    uint64_t m_withheldFrame = 0;

    struct Sweep {
      uint32_t next = 0;
      ResidencyTotals totals;
      // Of all assets, once their changes are done
      uint64_t targetBytes = 0;
      uint32_t reduced = 0;
      uint32_t belowDemand = 0;
      uint32_t worstShortfall = 0;
      FirstCandidates<ShrinksBefore, s_maxRequests> shrinks;
      FirstCandidates<RefinesBefore, s_maxRequests> refines;
    };

    Sweep m_sweep;
    ResidencyStatistics m_statistics;

    // What use will come to when the changes under way are done: at least, and at most
    [[nodiscard]] uint64_t leastExpectedBytes() const;
    [[nodiscard]] uint64_t mostExpectedBytes() const;

    void startChange(uint32_t index,
                     uint32_t levels,
                     Assets& assets);

    // Takes the item's change out of the expected bytes
    void uncountChange(const Item& item);

    void followChanges(Assets& assets);

    void endChange(Item& item,
                   const ResidencySample& sample);

    // Looks at the next few assets, and decides after the last
    void sweep(bool urgent,
               Assets& assets);

    void visit(uint32_t index,
               Assets& assets);

    void addCandidate(uint32_t index,
                      const Item& item);

    // How many levels that a view shows it lacks
    [[nodiscard]] static uint32_t shortfall(const Item& item);

    [[nodiscard]] static bool isManaged(const Item& item);

    [[nodiscard]] bool mayShrink(const Item& item) const;

    [[nodiscard]] bool mayRefine(const Item& item) const;

    void finishSweep(Assets& assets);

    void updateWithheld(const ResidencyMarks& marks);

    void shrink(const ResidencyMarks& marks,
                Assets& assets);

    // Takes levels above the goals away, all but the first above levels of each, until there are bytes less. Returns
    // whether there were any.
    bool shrinkBy(uint64_t bytes,
                  uint32_t above,
                  Assets& assets);

    void refine(const ResidencyMarks& marks,
                Assets& assets);

    // Whether so many bytes can be asked for beside those under way
    [[nodiscard]] bool fitsUnderWay(uint64_t bytes,
                                    bool visible) const;

    void forget(uint32_t index);
  };

} // namespace vke

#endif //VKE_RESIDENCYPLANNER_H
