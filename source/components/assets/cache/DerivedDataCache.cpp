#include "DerivedDataCache.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <limits>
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

    // Sixteen hexadecimal digits
    constexpr size_t s_nameLength = 16;

    // No write takes this long, so what is older was left by a process that ended
    constexpr std::chrono::hours s_abandonedAfter { 1 };

#ifdef _WIN32
    std::filesystem::path environmentPath(const wchar_t* name)
    {
      wchar_t* value = nullptr;
      size_t length = 0;
      std::filesystem::path path;

      if (_wdupenv_s(&value, &length, name) == 0 && value != nullptr)
      {
        path = value;
      }

      std::free(value);

      return path;
    }
#else
    std::filesystem::path environmentPath(const char* name)
    {
      const char* value = std::getenv(name);

      return value != nullptr ? std::filesystem::path(value) : std::filesystem::path();
    }
#endif

    std::filesystem::path userCacheDirectory()
    {
#ifdef _WIN32
      return environmentPath(L"LOCALAPPDATA");
#else
      const std::filesystem::path home = environmentPath("HOME");

#ifdef __APPLE__
      return home / "Library" / "Caches";
#else
      const std::filesystem::path caches = environmentPath("XDG_CACHE_HOME");

      // The specification has a relative one ignored
      return caches.is_absolute() ? caches : home / ".cache";
#endif
#endif
    }

    // For the log. Not string(), which throws for what the narrow encoding lacks.
    std::string printable(const std::filesystem::path& path)
    {
      const std::u8string text = path.u8string();

      return { text.begin(), text.end() };
    }

    std::string nameOf(const CacheKey& key)
    {
      constexpr const char* digits = "0123456789abcdef";
      std::string name(s_nameLength, '0');

      for (size_t i = 0; i < s_nameLength; ++i)
      {
        name[i] = digits[(key.name >> (60 - 4 * i)) & 0xF];
      }

      return name;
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

  std::filesystem::path defaultCacheDirectory()
  {
    const std::filesystem::path caches = userCacheDirectory();

    return caches.is_absolute() ? caches / "VulkanEngine" / "DerivedData" : std::filesystem::path();
  }

  std::shared_ptr<DerivedDataCache> DerivedDataCache::create(std::filesystem::path directory,
                                                             const uint64_t maxBytes,
                                                             JobPool& jobPool)
  {
    if (directory.empty())
    {
      directory = defaultCacheDirectory();
    }

    // Absolute, so that a change of the working directory does not move it
    std::error_code error;
    directory = directory.empty() ? directory : std::filesystem::absolute(directory, error);

    if (!directory.empty() && !error)
    {
      std::filesystem::create_directories(directory, error);
    }

    if (directory.empty() || error)
    {
      std::cerr << "No derived data cache: " << (directory.empty() ? "the user has no cache directory"
                                                                   : printable(directory) + " cannot be created")
                << std::endl;

      return nullptr;
    }

    // Not make_shared, which cannot reach the constructor
    std::shared_ptr<DerivedDataCache> cache(new DerivedDataCache(std::move(directory), maxBytes, jobPool));

    cache->schedule();

    return cache;
  }

  DerivedDataCache::DerivedDataCache(std::filesystem::path directory,
                                     const uint64_t maxBytes,
                                     JobPool& jobPool)
    : m_directory(std::move(directory)),
      m_maxBytes(maxBytes),
      m_jobPool(jobPool),
      m_trimAt(maxBytes)
  {
  }

  std::filesystem::path DerivedDataCache::pathOf(const CacheKey& key) const
  {
    return m_directory / (nameOf(key) + s_entryExtension);
  }

  std::optional<CacheFileReader> DerivedDataCache::find(const CacheKey& key) const
  {
    return CacheFileReader::find(pathOf(key), key);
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

  void DerivedDataCache::write(CacheEntry entry)
  {
    try
    {
      enqueue(std::move(entry));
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

  void DerivedDataCache::enqueue(CacheEntry entry)
  {
    const uint64_t bytes = entry.byteCount();

    // Freed without the lock
    CacheEntry replaced;

    const std::lock_guard lock(m_mutex);

    ++m_statistics.misses;

    const auto writing = m_writing.find(entry.key.name);

    if (!m_writable || m_cancellation.isCancelled() || (writing != m_writing.end() && writing->second == entry.key))
    {
      return;
    }

    if (writing != m_writing.end())
    {
      replaced = takeWaiting(entry.key.name);
    }

    const bool fits = m_waitingBytes == 0 || bytes <= maxWaitingBytes - std::min(maxWaitingBytes, m_waitingBytes);

    if (!fits || bytes > m_maxBytes || entry.sections.size() > s_maxCacheSections)
    {
      ++m_statistics.entriesDropped;
      return;
    }

    const CacheKey key = entry.key;

    m_writes.push_back(std::move(entry));
    m_waitingBytes += bytes;
    // Last, as without it the entry is only written twice
    m_writing.insert_or_assign(key.name, key);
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

  void DerivedDataCache::cancel()
  {
    m_cancellation.cancel();

    // Freed without the lock
    std::deque<CacheEntry> dropped;

    const std::lock_guard lock(m_mutex);

    dropped.swap(m_writes);
    m_used.clear();
    m_trimDue = false;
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
    return !m_cancellation.isCancelled() && (m_trimDue || !m_used.empty() || !m_writes.empty());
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

  void DerivedDataCache::scheduleNext()
  {
    {
      const std::lock_guard lock(m_mutex);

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
    {
      const Task task = takeTask();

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

    scheduleNext();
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

    if (m_trimDue)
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
      case Task::Kind::trim:
        trim();
        break;
      case Task::Kind::touch:
        touch(task.touched);
        break;
      case Task::Kind::write:
        finishWrite(task.entry, writeEntry(task.entry));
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
      std::error_code error;
      std::filesystem::create_directories(m_directory, error);

      return error ? CacheWriteResult::failed : writeCacheFile(pathOf(entry.key), entry, m_cancellation);
    }
    catch (const std::exception&)
    {
      // Out of memory
      return CacheWriteResult::dropped;
    }
  }

  void DerivedDataCache::finishWrite(const CacheEntry& entry,
                                     const CacheWriteResult result)
  {
    const uint64_t bytes = entry.byteCount();

    // Freed without the lock
    std::deque<CacheEntry> dropped;

    const std::lock_guard lock(m_mutex);

    // A newer one may wait by now
    if (const auto writing = m_writing.find(entry.key.name); writing != m_writing.end() && writing->second == entry.key)
    {
      m_writing.erase(writing);
    }

    m_waitingBytes -= bytes;

    if (result == CacheWriteResult::written)
    {
      ++m_statistics.entriesWritten;
      m_statistics.bytesWritten += bytes;
      m_storedBytes += bytes;
      m_trimDue = m_storedBytes > m_trimAt;
      return;
    }

    ++m_statistics.entriesDropped;

    if (result == CacheWriteResult::failed && m_writable)
    {
      std::cerr << "The derived data cache cannot write to " << printable(m_directory) << " and stores nothing more"
                << std::endl;
      m_writable = false;
      m_statistics.entriesDropped += m_writes.size();
      dropped.swap(m_writes);
    }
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

  void DerivedDataCache::trim()
  {
    std::vector<StoredEntry> entries = listEntries();
    const size_t evictions = chooseEvictions(entries, m_maxBytes);
    uint64_t bytes = 0;
    uint64_t evicted = 0;

    for (size_t i = 0; i < entries.size(); ++i)
    {
      std::error_code error;

      // One that another process reads stays on Windows
      if (i < evictions && !m_cancellation.isCancelled() && std::filesystem::remove(entries[i].path, error))
      {
        ++evicted;
      }
      else
      {
        bytes += entries[i].bytes;
      }
    }

    const std::lock_guard lock(m_mutex);

    m_statistics.entriesEvicted += evicted;
    m_storedBytes = bytes;
    // Not at once again when some could not be deleted
    m_trimAt = std::max(m_maxBytes, bytes + m_maxBytes / 10);
  }

} // namespace vke
