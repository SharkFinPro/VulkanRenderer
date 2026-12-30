#ifndef VKE_DERIVEDDATACACHE_H
#define VKE_DERIVEDDATACACHE_H

#include "CacheFile.h"
#include "utilities/JobPool.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace vke {

  // Since the engine was created
  struct CacheStatistics {
    // Asked for and found, or made from the source instead. What is too small to be stored counts as neither.
    uint64_t hits = 0;
    uint64_t misses = 0;
    // From entries that were found, their headers included
    uint64_t bytesRead = 0;
    uint64_t bytesWritten = 0;
    uint64_t entriesWritten = 0;
    // Not stored: too much waited to be written already, a newer state of the same took its place there, the write did
    // not succeed, there was no memory for it, or the source changed while it was read
    uint64_t entriesDropped = 0;
    uint64_t entriesEvicted = 0;
    // Whether something still waits to be written or tidied up, or is being. Never false in between.
    bool busy = false;
  };

  // How the write of an entry went, for whoever may let go of what is in it once it is there. The cache sets it, on any
  // thread; reading it takes no lock.
  class CacheReceipt {
  public:
    enum class State : uint8_t {
      waiting,
      // The entry's file is there, for as long as nothing deletes it
      stored,
      // It never will be
      dropped
    };

    [[nodiscard]] State getState() const
    {
      return m_state.load(std::memory_order_acquire);
    }

    // The first call counts
    void finish(const State state)
    {
      State waiting = State::waiting;

      m_state.compare_exchange_strong(waiting, state, std::memory_order_acq_rel);
    }

  private:
    std::atomic<State> m_state { State::waiting };
  };

  // For a receipt that nobody may have asked for
  inline void finishReceipt(const std::shared_ptr<CacheReceipt>& receipt,
                            const CacheReceipt::State state)
  {
    if (receipt)
    {
      receipt->finish(state);
    }
  }

  // The file of an entry as a trim finds it
  struct StoredEntry {
    std::filesystem::path path;
    uint64_t bytes = 0;
    std::filesystem::file_time_type lastUse;
  };

  // Moves the entries to delete to the front, those unused for longest, and returns how many. None while all of them
  // take at most maxBytes; else as many as it takes to get a tenth below that, so that the next ones have room.
  [[nodiscard]] size_t chooseEvictions(std::span<StoredEntry> entries,
                                       uint64_t maxBytes);

  // What stays free on a disk of so many bytes when the cache writes to it: a twentieth, so that the user's other
  // programs do not run into a full disk because of files that can be made again, but not less than what an update of
  // the system may need nor more than makes sense on a large disk.
  [[nodiscard]] constexpr uint64_t reservedDiskBytes(const uint64_t capacity)
  {
    return std::clamp<uint64_t>(capacity / 20, 1ull << 30, 16ull << 30);
  }

  // Keeps what was made from assets as files, for the next time they are loaded (docs/architecture/resources.md,
  // Derived data cache). Any thread. Reading happens on the calling thread, everything else on the job pool, one thing
  // at a time. Nothing here throws or fails for the caller: what cannot be read was never stored, and what cannot be
  // written is not. Engine independent: checked by the derivedDataCache headless test.
  class DerivedDataCache : public std::enable_shared_from_this<DerivedDataCache> {
  public:
    // An empty directory is the default one (CacheDirectory.h). Returns null, after a line in the log, when it cannot
    // be created. The pool may go once cancel was called. What no write takes of the disk is reservedDiskBytes unless
    // given.
    [[nodiscard]] static std::shared_ptr<DerivedDataCache> create(std::filesystem::path directory,
                                                                  uint64_t maxBytes,
                                                                  JobPool& jobPool,
                                                                  std::optional<uint64_t> reservedBytes = {});

    DerivedDataCache(const DerivedDataCache&) = delete;
    DerivedDataCache& operator=(const DerivedDataCache&) = delete;

    // The entry of the key, unless there is none or it is damaged or out of date. The caller checks that what it holds
    // makes sense and says how that went, as one of the two below.
    [[nodiscard]] std::optional<CacheFileReader> find(const CacheKey& key) const;

    // The entry was of use, and so is worth keeping
    void countHit(const CacheKey& key,
                  uint64_t bytesRead);

    // What the key names was made from its source. Stores it, some time later, in place of what still waits under that
    // name with another stamp. The receipt, if there is one, says whether it was.
    void write(CacheEntry entry,
               std::shared_ptr<CacheReceipt> receipt = nullptr);

    // The same, but it cannot be stored
    void countNotStored();

    // Deletes every entry, some time later, but none is found from now on. What waits to be written is dropped, and
    // what is made after this is stored again. Leaves files alone that are not the cache's own and those that other
    // processes are writing; on Windows also an entry that is being read.
    void clear();

    // Drops what waits and stops what runs at its next step. For the engine's teardown, which waits for the running
    // job. Reading goes on.
    void cancel();

    [[nodiscard]] CacheStatistics getStatistics() const;

    [[nodiscard]] std::filesystem::path pathOf(const CacheKey& key) const;

  private:
    // One of these at a time. None is urgent, and more would only compete for the disk.
    struct Task {
      enum class Kind : uint8_t { none, clear, trim, touch, write };

      Kind kind = Kind::none;
      std::vector<CacheKey> touched;
      CacheEntry entry;
    };

    // Says that the entry was dropped unless it was stored, wherever on the way that happens. Move-only.
    class OpenReceipt {
    public:
      explicit OpenReceipt(std::shared_ptr<CacheReceipt> receipt);

      ~OpenReceipt();

      OpenReceipt(OpenReceipt&& other) noexcept = default;
      OpenReceipt& operator=(OpenReceipt&& other) noexcept;

      void finish(CacheReceipt::State state) const;

    private:
      // Null for a caller that does not ask, and once moved from
      std::shared_ptr<CacheReceipt> m_receipt;
    };

    // An entry that waits or is being written
    struct Writing {
      CacheKey key;
      // Of everyone who asked for the same
      std::vector<OpenReceipt> receipts;
    };

    std::filesystem::path m_directory;
    uint64_t m_maxBytes;
    std::optional<uint64_t> m_reservedBytes;

    // Not a weak pointer: a job that locked one could end up destroying the pool it runs on
    JobPool& m_jobPool;

    CancellationToken m_cancellation;

    mutable std::mutex m_mutex;

    // Everything below is guarded by the mutex

    CacheStatistics m_statistics;

    std::deque<CacheEntry> m_writes;

    // With the one being written
    uint64_t m_waitingBytes = 0;

    // By name, the newest of the entries that wait or are being written, which need not be written twice
    std::unordered_map<uint64_t, Writing> m_writing;

    // Used since the last touch
    std::vector<CacheKey> m_used;

    // What the directory holds as far as this process knows, and when to look again
    uint64_t m_storedBytes = 0;
    uint64_t m_trimAt = 0;
    bool m_trimDue = true;

    // Until all of them are gone
    bool m_clearDue = false;

    // Off for good once a write failed
    bool m_writable = true;

    // Whether a job is submitted or runs, and whether it runs. One that is submitted when the pool goes never does.
    bool m_scheduled = false;
    bool m_running = false;

    DerivedDataCache(std::filesystem::path directory,
                     uint64_t maxBytes,
                     JobPool& jobPool,
                     std::optional<uint64_t> reservedBytes);

    // Returns the waiting entry that this one replaces, or an empty one, to be freed without the lock
    [[nodiscard]] CacheEntry enqueue(CacheEntry entry,
                                     OpenReceipt receipt);

    // With the mutex held: takes the entry of the name out of those that wait, if there is one
    [[nodiscard]] CacheEntry takeWaiting(uint64_t name);

    // Submits a job unless there is one or nothing to do
    void schedule();

    // The same for a job that ends, which did the task
    void scheduleNext(Task::Kind finished);

    void submit();

    // With the mutex held
    [[nodiscard]] bool hasWork() const;

    void runNext();

    [[nodiscard]] Task takeTask();

    void run(const Task& task);

    [[nodiscard]] CacheWriteResult writeEntry(const CacheEntry& entry) const;

    // With the mutex held: the entry's write is over
    void finishReceipts(const CacheKey& key,
                        CacheReceipt::State state);

    // Returns what is dropped with a write that failed, to be freed without the lock
    [[nodiscard]] std::deque<CacheEntry> finishWrite(const CacheEntry& entry,
                                                     CacheWriteResult result);

    // Marks them as used last. The file's time is all that says so, as other processes use the same files.
    void touch(const std::vector<CacheKey>& keys) const;

    // Whether the disk has room for bytes more beside what stays free
    [[nodiscard]] bool hasRoom(uint64_t bytes) const;

    // Deletes what is too much
    void trim();

    void deleteAll();

    // Deletes the first count entries, as far as that is possible, and notes what is left. Returns how many went.
    uint64_t deleteEntries(const std::vector<StoredEntry>& entries,
                           size_t count);

    // Deletes what writes that were never finished left behind
    [[nodiscard]] std::vector<StoredEntry> listEntries() const;
  };

} // namespace vke

#endif //VKE_DERIVEDDATACACHE_H
