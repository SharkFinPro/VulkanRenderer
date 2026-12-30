#ifndef VKE_DERIVEDDATACACHE_H
#define VKE_DERIVEDDATACACHE_H

#include "CacheFile.h"
#include "utilities/JobPool.h"
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_set>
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
    // Not stored: too much waited to be written already, or the write did not succeed
    uint64_t entriesDropped = 0;
    uint64_t entriesEvicted = 0;
    // Whether something still waits to be written or tidied up
    bool busy = false;
  };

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

  // Where the engine's caches go unless told otherwise: the user's directory for data that can be made again. Empty when
  // the environment names none.
  [[nodiscard]] std::filesystem::path defaultCacheDirectory();

  // Keeps what was made from assets as files, for the next time they are loaded (docs/architecture/resources.md, Derived
  // data cache). Any thread. Reading happens on the calling thread, everything else on the job pool, one thing at a time.
  // Nothing here throws or fails for the caller: what cannot be read was never stored, and what cannot be written is
  // not. Engine independent: checked by the derivedDataCache headless test.
  class DerivedDataCache : public std::enable_shared_from_this<DerivedDataCache> {
  public:
    // An empty directory is the default one. Returns null, after a line in the log, when it cannot be created. The pool
    // may go once cancel was called.
    [[nodiscard]] static std::shared_ptr<DerivedDataCache> create(std::filesystem::path directory,
                                                                  uint64_t maxBytes,
                                                                  JobPool& jobPool);

    DerivedDataCache(const DerivedDataCache&) = delete;
    DerivedDataCache& operator=(const DerivedDataCache&) = delete;

    // The entry of the key, unless there is none or it is damaged or out of date. The caller checks that what it holds
    // makes sense and says how that went, as one of the two below.
    [[nodiscard]] std::optional<CacheFileReader> open(const CacheKey& key) const;

    // The entry was of use, and so is worth keeping
    void countHit(const CacheKey& key,
                  uint64_t bytesRead);

    // What the key names was made from its source. Stores it, some time later.
    void write(CacheEntry entry);

    // Drops what waits and stops what runs at its next step. For the engine's teardown, which waits for the running job.
    // Reading goes on.
    void cancel();

    [[nodiscard]] CacheStatistics getStatistics() const;

    [[nodiscard]] std::filesystem::path pathOf(const CacheKey& key) const;

  private:
    // One of these at a time. None is urgent, and more would only compete for the disk.
    struct Task {
      enum class Kind : uint8_t { none, trim, touch, write };

      Kind kind = Kind::none;
      std::vector<CacheKey> touched;
      CacheEntry entry;
    };

    std::filesystem::path m_directory;
    uint64_t m_maxBytes;

    // Not a weak pointer: a job that locked one could end up destroying the pool it runs on
    JobPool& m_jobPool;

    CancellationToken m_cancellation;

    mutable std::mutex m_mutex;

    // Everything below is guarded by the mutex

    CacheStatistics m_statistics;

    std::deque<CacheEntry> m_writes;
    uint64_t m_waitingBytes = 0;

    // The entries that wait or are being written, which need not be written twice
    std::unordered_set<uint64_t> m_writing;

    // Used since the last touch
    std::vector<CacheKey> m_used;

    // What the directory holds as far as this process knows, and when to look again
    uint64_t m_storedBytes = 0;
    uint64_t m_trimAt = 0;
    bool m_trimDue = true;

    // Off for good once a write failed
    bool m_writable = true;

    // Whether a job is submitted or runs
    bool m_scheduled = false;

    DerivedDataCache(std::filesystem::path directory,
                     uint64_t maxBytes,
                     JobPool& jobPool);

    // Whether the entry was taken
    [[nodiscard]] bool enqueue(CacheEntry entry);

    // Submits a job unless there is one or nothing to do
    void schedule();

    // With the mutex held
    [[nodiscard]] bool hasWork() const;

    void runNext();

    [[nodiscard]] Task takeTask();

    void run(const Task& task);

    void writeEntry(const CacheEntry& entry);

    void finishWrite(const CacheEntry& entry,
                     CacheWriteResult result);

    // Marks them as used last. The file's time is all that says so, as other processes use the same files.
    void touch(const std::vector<CacheKey>& keys) const;

    // Deletes what is too much, and what writes that were never finished left behind
    void trim();

    [[nodiscard]] std::vector<StoredEntry> listEntries() const;
  };

} // namespace vke

#endif //VKE_DERIVEDDATACACHE_H
