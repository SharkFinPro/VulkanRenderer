#include "DerivedDataCache.h"
#include "CacheDirectory.h"
#include "utilities/Hash64.h"
#include <algorithm>
#include <chrono>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace vke {

  namespace {

    // The most bytes that wait to be written, unless there is only one entry: they stay in memory until then
    constexpr uint64_t maxWaitingBytes = 512ull * 1024 * 1024;

    // Behind everything else
    constexpr int jobPriority = std::numeric_limits<int>::min();

    constexpr const char* s_entryExtension = ".vkecache";

    // Of the hexadecimal digits before it
    constexpr size_t s_nameLength = 16;

    // No write takes this long, so what is older was left by a process that ended
    constexpr std::chrono::hours s_abandonedAfter { 1 };

    // For the log. Not string(), which throws for what the narrow encoding lacks.
    std::string printable(const std::filesystem::path& path)
    {
      try
      {
        const std::u8string text = path.u8string();

        return { text.begin(), text.end() };
      }
      catch (const std::exception&)
      {
        // Windows allows names that are no text
        return "its directory";
      }
    }

    // Whether the name is one the cache gives, followed by what the rest says. The directory may hold others' files.
    enum class FileKind : uint8_t { foreign, entry, temporary };

    FileKind kindOf(const std::filesystem::path& path)
    {
      // As the system stores them, since not every name has another encoding
      using Name = std::filesystem::path::string_type;

      const Name name = path.filename().native();
      const Name entryExtension = std::filesystem::path(s_entryExtension).native();
      const Name temporaryExtension = std::filesystem::path(TemporaryFile::s_extension).native();

      const bool named = name.size() >= s_nameLength + entryExtension.size() &&
                         std::all_of(name.begin(), name.begin() + s_nameLength, [](const Name::value_type c) {
                           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                         }) && name.compare(s_nameLength, entryExtension.size(), entryExtension) == 0;

      if (!named)
      {
        return FileKind::foreign;
      }

      if (name.size() == s_nameLength + entryExtension.size())
      {
        return FileKind::entry;
      }

      return name.ends_with(temporaryExtension) ? FileKind::temporary : FileKind::foreign;
    }

  } // namespace

  size_t chooseEvictions(const std::span<StoredEntry> entries,
                         const uint64_t maxBytes)
  {
    uint64_t bytes = 0;

    for (const StoredEntry& entry : entries)
    {
      bytes += entry.bytes;
    }

    if (bytes <= maxBytes)
    {
      return 0;
    }

    std::ranges::sort(entries, {}, &StoredEntry::lastUse);

    const uint64_t target = maxBytes - maxBytes / 10;
    size_t count = 0;

    while (bytes > target)
    {
      bytes -= entries[count].bytes;
      ++count;
    }

    return count;
  }

  std::shared_ptr<DerivedDataCache> DerivedDataCache::create(std::filesystem::path directory,
                                                             const uint64_t maxBytes,
                                                             JobPool& jobPool,
                                                             const std::optional<uint64_t> reservedBytes)
  {
    try
    {
      if (directory.empty())
      {
        directory = defaultCacheDirectory();
      }

      if (directory.empty())
      {
        throw std::runtime_error("the user has no cache directory");
      }

      // Absolute, so that a change of the working directory does not move it
      directory = std::filesystem::absolute(directory);

      if (!createCacheDirectory(directory))
      {
        throw std::runtime_error(printable(directory) + " cannot be created");
      }

      // Not make_shared, which cannot reach the constructor
      std::shared_ptr<DerivedDataCache> cache(
        new DerivedDataCache(std::move(directory), maxBytes, jobPool, reservedBytes));

      cache->schedule();

      return cache;
    }
    catch (const std::exception& e)
    {
      std::cerr << "No derived data cache: " << e.what() << std::endl;

      return nullptr;
    }
  }

  DerivedDataCache::DerivedDataCache(std::filesystem::path directory,
                                     const uint64_t maxBytes,
                                     JobPool& jobPool,
                                     const std::optional<uint64_t> reservedBytes)
    : m_directory(std::move(directory)),
      m_maxBytes(maxBytes),
      m_reservedBytes(reservedBytes),
      m_jobPool(jobPool),
      m_trimAt(maxBytes)
  {
  }

  std::filesystem::path DerivedDataCache::pathOf(const CacheKey& key) const
  {
    return m_directory / (toHexadecimal(key.name) + s_entryExtension);
  }

  std::optional<CacheFileReader> DerivedDataCache::find(const CacheKey& key) const
  {
    {
      const std::lock_guard lock(m_mutex);

      if (m_clearDue)
      {
        return std::nullopt;
      }
    }

    try
    {
      return CacheFileReader::find(pathOf(key), key);
    }
    catch (const std::exception&)
    {
      // Out of memory
      return std::nullopt;
    }
  }

  void DerivedDataCache::countHit(const CacheKey& key,
                                  const uint64_t bytesRead)
  {
    try
    {
      const std::lock_guard lock(m_mutex);

      ++m_statistics.hits;
      m_statistics.bytesRead += bytesRead;

      // Once for a file that is loaded over and over
      if (m_writable && (m_used.empty() || !(m_used.back() == key)))
      {
        m_used.push_back(key);
      }
    }
    catch (const std::exception&)
    {
      // No memory to remember that it was used: it is only evicted earlier
    }

    schedule();
  }

  DerivedDataCache::OpenReceipt::OpenReceipt(std::shared_ptr<CacheReceipt> receipt)
    : m_receipt(std::move(receipt))
  {
  }

  DerivedDataCache::OpenReceipt::~OpenReceipt()
  {
    finish(CacheReceipt::State::dropped);
  }

  DerivedDataCache::OpenReceipt& DerivedDataCache::OpenReceipt::operator=(OpenReceipt&& other) noexcept
  {
    std::swap(m_receipt, other.m_receipt);

    return *this;
  }

  void DerivedDataCache::OpenReceipt::finish(const CacheReceipt::State state) const
  {
    if (m_receipt)
    {
      m_receipt->finish(state);
    }
  }

  void DerivedDataCache::write(CacheEntry entry,
                               std::shared_ptr<CacheReceipt> receipt)
  {
    try
    {
      // What it takes the place of comes back to be freed here, without the lock
      static_cast<void>(enqueue(std::move(entry), OpenReceipt(std::move(receipt))));
    }
    catch (const std::exception&)
    {
      // No memory for the queue
      const std::lock_guard lock(m_mutex);

      ++m_statistics.entriesDropped;
    }

    schedule();
  }

  void DerivedDataCache::countNotStored()
  {
    const std::lock_guard lock(m_mutex);

    ++m_statistics.misses;
    ++m_statistics.entriesDropped;
  }

  CacheEntry DerivedDataCache::enqueue(CacheEntry entry,
                                       OpenReceipt receipt)
  {
    const uint64_t bytes = entry.byteCount();

    // Before the lock, so that a throw does not free it under it
    CacheEntry replaced;

    const std::lock_guard lock(m_mutex);

    ++m_statistics.misses;

    const auto writing = m_writing.find(entry.key.name);

    if (!m_writable || m_cancellation.isCancelled())
    {
      return replaced;
    }

    if (writing != m_writing.end() && writing->second.key == entry.key)
    {
      writing->second.receipts.push_back(std::move(receipt));
      return replaced;
    }

    if (writing != m_writing.end())
    {
      replaced = takeWaiting(entry.key.name);
    }

    const bool fits = m_waitingBytes == 0 || bytes <= maxWaitingBytes - std::min(maxWaitingBytes, m_waitingBytes);

    if (!fits || bytes > m_maxBytes || entry.sections.size() > s_maxCacheSections)
    {
      ++m_statistics.entriesDropped;
      return replaced;
    }

    Writing waiting { .key = entry.key, .receipts = {} };
    waiting.receipts.push_back(std::move(receipt));

    m_writes.push_back(std::move(entry));
    m_waitingBytes += bytes;
    // Last, as without it the entry is only written twice
    m_writing.insert_or_assign(waiting.key.name, std::move(waiting));

    return replaced;
  }

  CacheEntry DerivedDataCache::takeWaiting(const uint64_t name)
  {
    const auto waiting = std::ranges::find(m_writes, name, [](const CacheEntry& entry) { return entry.key.name; });

    // It is being written, and the new one after it
    if (waiting == m_writes.end())
    {
      return {};
    }

    CacheEntry taken = std::move(*waiting);

    m_writes.erase(waiting);
    m_writing.erase(name);
    m_waitingBytes -= taken.byteCount();
    ++m_statistics.entriesDropped;

    return taken;
  }

  void DerivedDataCache::clear()
  {
    {
      // Freed without the lock
      std::deque<CacheEntry> dropped;

      const std::lock_guard lock(m_mutex);

      if (m_cancellation.isCancelled())
      {
        return;
      }

      dropped.swap(m_writes);

      for (const CacheEntry& entry : dropped)
      {
        m_waitingBytes -= entry.byteCount();
        m_writing.erase(entry.key.name);
      }

      m_statistics.entriesDropped += dropped.size();
      m_used.clear();
      m_clearDue = true;
    }

    schedule();
  }

  void DerivedDataCache::cancel()
  {
    m_cancellation.cancel();

    // Freed without the lock
    std::deque<CacheEntry> dropped;

    const std::lock_guard lock(m_mutex);

    dropped.swap(m_writes);
    m_writing.clear();
    m_used.clear();
    m_trimDue = false;
    m_clearDue = false;
  }

  CacheStatistics DerivedDataCache::getStatistics() const
  {
    const std::lock_guard lock(m_mutex);

    CacheStatistics statistics = m_statistics;
    // Once cancelled nothing more begins, though a job may still be submitted
    statistics.busy = m_running || (!m_cancellation.isCancelled() && (m_scheduled || hasWork()));

    return statistics;
  }

  bool DerivedDataCache::hasWork() const
  {
    return !m_cancellation.isCancelled() && (m_clearDue || m_trimDue || !m_used.empty() || !m_writes.empty());
  }

  void DerivedDataCache::schedule()
  {
    {
      const std::lock_guard lock(m_mutex);

      if (m_scheduled || !hasWork())
      {
        return;
      }

      m_scheduled = true;
    }

    submit();
  }

  void DerivedDataCache::scheduleNext(const Task::Kind finished)
  {
    {
      const std::lock_guard lock(m_mutex);

      m_clearDue = m_clearDue && finished != Task::Kind::clear;
      m_running = false;
      m_scheduled = hasWork();

      if (!m_scheduled)
      {
        return;
      }
    }

    submit();
  }

  void DerivedDataCache::submit()
  {
    try
    {
      m_jobPool.submit(Job([cache = shared_from_this()] { cache->runNext(); }), jobPriority);
    }
    catch (const std::exception&)
    {
      // No memory for the job: what waits goes with the next one
      const std::lock_guard lock(m_mutex);

      m_scheduled = false;
    }
  }

  // One task per job, so that a pool of one worker gets to other jobs in between
  void DerivedDataCache::runNext()
  {
    Task::Kind finished = Task::Kind::none;

    {
      const Task task = takeTask();
      finished = task.kind;

      try
      {
        run(task);
      }
      catch (const std::exception& e)
      {
        // Out of memory
        std::cerr << "Derived data cache: " << e.what() << std::endl;
      }
    }

    scheduleNext(finished);
  }

  DerivedDataCache::Task DerivedDataCache::takeTask()
  {
    const std::lock_guard lock(m_mutex);

    Task task;
    m_running = true;

    if (!hasWork())
    {
      return task;
    }

    if (m_clearDue)
    {
      task.kind = Task::Kind::clear;
    }
    else if (m_trimDue)
    {
      task.kind = Task::Kind::trim;
      m_trimDue = false;
    }
    else if (!m_used.empty())
    {
      task.kind = Task::Kind::touch;
      task.touched.swap(m_used);
    }
    else
    {
      task.kind = Task::Kind::write;
      task.entry = std::move(m_writes.front());
      m_writes.pop_front();
    }

    return task;
  }

  void DerivedDataCache::run(const Task& task)
  {
    switch (task.kind)
    {
      case Task::Kind::clear:
        deleteAll();
        break;
      case Task::Kind::trim:
        trim();
        break;
      case Task::Kind::touch:
        touch(task.touched);
        break;
      case Task::Kind::write:
        // What a failure gives up comes back to be freed here, without the lock
        static_cast<void>(finishWrite(task.entry, writeEntry(task.entry)));
        break;
      case Task::Kind::none:
        break;
    }
  }

  CacheWriteResult DerivedDataCache::writeEntry(const CacheEntry& entry) const
  {
    try
    {
      // It may have been deleted since
      if (!createCacheDirectory(m_directory))
      {
        return CacheWriteResult::failed;
      }

      return hasRoom(entry.byteCount()) ? writeCacheFile(pathOf(entry.key), entry, m_cancellation)
                                        : CacheWriteResult::dropped;
    }
    catch (const std::exception&)
    {
      // Out of memory
      return CacheWriteResult::dropped;
    }
  }

  void DerivedDataCache::finishReceipts(const CacheKey& key,
                                        const CacheReceipt::State state)
  {
    const auto writing = m_writing.find(key.name);

    // A newer one may wait by now
    if (writing == m_writing.end() || !(writing->second.key == key))
    {
      return;
    }

    for (const OpenReceipt& receipt : writing->second.receipts)
    {
      receipt.finish(state);
    }

    m_writing.erase(writing);
  }

  std::deque<CacheEntry> DerivedDataCache::finishWrite(const CacheEntry& entry,
                                                       const CacheWriteResult result)
  {
    const uint64_t bytes = entry.byteCount();

    // Before the lock, so that a throw does not free them under it
    std::deque<CacheEntry> dropped;

    const std::lock_guard lock(m_mutex);

    const bool written = result == CacheWriteResult::written;

    // A clear that is due deletes it next
    finishReceipts(entry.key, written && !m_clearDue ? CacheReceipt::State::stored : CacheReceipt::State::dropped);

    m_waitingBytes -= bytes;

    if (written)
    {
      ++m_statistics.entriesWritten;
      m_statistics.bytesWritten += bytes;
      m_storedBytes += bytes;
      m_trimDue = m_storedBytes > m_trimAt;
      return dropped;
    }

    ++m_statistics.entriesDropped;

    if (result == CacheWriteResult::failed && m_writable)
    {
      std::cerr << "The derived data cache cannot write to " << printable(m_directory) << " and stores nothing more"
                << std::endl;
      m_writable = false;
      m_statistics.entriesDropped += m_writes.size();
      dropped.swap(m_writes);
      m_writing.clear();
    }

    return dropped;
  }

  void DerivedDataCache::touch(const std::vector<CacheKey>& keys) const
  {
    for (const CacheKey& key : keys)
    {
      std::error_code ignored;
      std::filesystem::last_write_time(pathOf(key), std::filesystem::file_time_type::clock::now(), ignored);
    }
  }

  std::vector<StoredEntry> DerivedDataCache::listEntries() const
  {
    const auto abandoned = std::filesystem::file_time_type::clock::now() - s_abandonedAfter;
    std::vector<StoredEntry> entries;
    std::error_code error;

    for (std::filesystem::directory_iterator file(m_directory, error), end; !error && file != end; file.increment(error))
    {
      if (m_cancellation.isCancelled())
      {
        return {};
      }

      const FileKind kind = kindOf(file->path());
      std::error_code gone;

      if (kind == FileKind::foreign || !file->is_regular_file(gone))
      {
        continue;
      }

      const uint64_t bytes = file->file_size(gone);
      const auto lastUse = gone ? abandoned : file->last_write_time(gone);

      if (gone)
      {
        continue;
      }

      if (kind == FileKind::entry)
      {
        entries.push_back({ .path = file->path(), .bytes = bytes, .lastUse = lastUse });
      }
      else if (lastUse < abandoned)
      {
        std::error_code ignored;
        std::filesystem::remove(file->path(), ignored);
      }
    }

    return entries;
  }

  bool DerivedDataCache::hasRoom(const uint64_t bytes) const
  {
    std::error_code error;
    const std::filesystem::space_info space = std::filesystem::space(m_directory, error);

    // Unknown: the write shows it
    if (error)
    {
      return true;
    }

    const uint64_t reserved = m_reservedBytes.value_or(reservedDiskBytes(space.capacity));

    return space.available >= reserved && space.available - reserved >= bytes;
  }

  void DerivedDataCache::trim()
  {
    std::vector<StoredEntry> entries = listEntries();
    const size_t evictions = chooseEvictions(entries, m_maxBytes);
    const uint64_t evicted = deleteEntries(entries, evictions);

    const std::lock_guard lock(m_mutex);

    m_statistics.entriesEvicted += evicted;
  }

  void DerivedDataCache::deleteAll()
  {
    const std::vector<StoredEntry> entries = listEntries();

    deleteEntries(entries, entries.size());
  }

  uint64_t DerivedDataCache::deleteEntries(const std::vector<StoredEntry>& entries,
                                           const size_t count)
  {
    uint64_t bytes = 0;
    uint64_t deleted = 0;

    for (size_t i = 0; i < entries.size(); ++i)
    {
      std::error_code error;

      // One that is being read stays on Windows
      if (i < count && !m_cancellation.isCancelled() && std::filesystem::remove(entries[i].path, error))
      {
        ++deleted;
      }
      else
      {
        bytes += entries[i].bytes;
      }
    }

    const std::lock_guard lock(m_mutex);

    m_storedBytes = bytes;
    // Not at once again when some could not be deleted
    m_trimAt = std::max(m_maxBytes, bytes + m_maxBytes / 10);

    return deleted;
  }

} // namespace vke
