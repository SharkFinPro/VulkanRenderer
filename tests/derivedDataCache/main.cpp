// Headless checks of the derived data cache: its hash, the format of its files against every kind of damage, and the
// store (concurrent use, failing writes, eviction). MipChecks.cpp and LodChecks.cpp check the textures' and models' use
// of it. No engine, no GPU: ctest runs this. All files are in a directory of its own under the system's temporary one,
// deleted at the end. derivedDataCache --time prints what its steps cost.
#include "Checks.h"
#include "source/components/assets/cache/CacheDirectory.h"
#include "source/components/assets/cache/CacheFile.h"
#include "source/components/assets/cache/RegularFile.h"
#include "source/utilities/Hash64.h"
#include "source/utilities/JobPool.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <numeric>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>
#ifndef _WIN32
#include <csignal>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

  using vke::CacheFileReader;
  using vke::CacheKey;
  using vke::CacheKind;
  using vke::CacheWriteResult;

  // Atomic, as threads check too
  std::atomic<int> g_checks = 0;
  std::atomic<int> g_failures = 0;

  constexpr CacheKey s_key { .kind = CacheKind::modelLods, .name = 0x0123456789abcdef, .stamp = 42 };

  CacheKey numberedKey(const uint64_t i)
  {
    return { .kind = CacheKind::mipChain, .name = i, .stamp = 1 };
  }

  // Sections, kept by the entry
  vke::CacheEntry makeEntry(const CacheKey& key,
                            std::vector<Bytes> sections)
  {
    const auto owner = std::make_shared<const std::vector<Bytes>>(std::move(sections));

    vke::CacheEntry entry;
    entry.key = key;
    entry.info = { 1, 2, 3, 4 };
    entry.owner = owner;

    for (const Bytes& section : *owner)
    {
      entry.sections.emplace_back(section);
    }

    return entry;
  }

  Bytes counting(const size_t size)
  {
    Bytes bytes(size);
    std::iota(bytes.begin(), bytes.end(), static_cast<unsigned char>(1));

    return bytes;
  }

  // The sections of an entry one after another, or nothing when any of it is not right
  std::optional<Bytes> readEntry(const std::filesystem::path& path,
                                 const CacheKey& key)
  {
    std::optional<CacheFileReader> reader = CacheFileReader::find(path, key);

    if (!reader)
    {
      return std::nullopt;
    }

    uint64_t size = 0;

    for (size_t i = 0; i < reader->getSectionCount(); ++i)
    {
      size += reader->getSectionBytes(i);
    }

    // The reader promises no more than the file has
    if (size > std::filesystem::file_size(path))
    {
      check(false, "sections are no larger than their file");
      return std::nullopt;
    }

    Bytes bytes(static_cast<size_t>(size));

    const bool whole = reader->readSections(0, reader->getSectionCount(), bytes.data());

    return whole ? std::optional(std::move(bytes)) : std::nullopt;
  }

  size_t fileCount(const std::filesystem::path& directory)
  {
    return static_cast<size_t>(std::distance(std::filesystem::directory_iterator(directory), {}));
  }

  uint64_t hashOf(const std::string_view text)
  {
    return vke::Hash64().update(text.data(), text.size()).digest();
  }

  void checkHash()
  {
    // Published values of XXH64
    check(hashOf("") == 0xEF46DB3751D8E999, "the hash of nothing");
    check(hashOf("a") == 0xD24EC4F1A98C6E5B, "of a byte");
    check(hashOf("abc") == 0x44BC2CF5AD770999, "of three bytes");
    check(hashOf("Nobody inspects the spammish repetition") == 0xFBCEA83C8A378BF1, "of more than a stripe");

    const Bytes bytes = counting(1000);
    const uint64_t whole = vke::Hash64().update(bytes.data(), bytes.size()).digest();
    bool same = true;

    for (size_t part = 1; part < 100; ++part)
    {
      vke::Hash64 hash;

      for (size_t at = 0; at < bytes.size(); at += part)
      {
        hash.update(bytes.data() + at, std::min(part, bytes.size() - at));
      }

      same = same && hash.digest() == whole;
    }

    check(same, "the parts it is given in do not matter");
    check(vke::Hash64(1).update(bytes.data(), bytes.size()).digest() != whole, "the seed does");
  }

  void checkReading(CacheFileReader& reader,
                    const Bytes& first,
                    const Bytes& last)
  {
    const uint64_t headerBytes = reader.getBytesRead();
    Bytes bytes(300);

    check(reader.readSections(0, 1, bytes.data()) && bytes == first, "reads one section");
    check(headerBytes < 1024 && reader.getBytesRead() == headerBytes + 300, "and nothing but that");
    check(reader.readSections(1, 1, nullptr) && reader.readSections(3, 0, nullptr), "an empty one");

    bytes.assign(5000, 0);
    check(reader.readSections(1, 2, bytes.data()) && bytes == last, "and several");
    check(!reader.readSections(3, 1, bytes.data()) && !reader.readSections(2, 2, bytes.data()),
          "but none that is not there");
  }

  void checkRoundTrip(const std::filesystem::path& directory)
  {
    const auto path = directory / "entry";
    const Bytes first = counting(300);
    const Bytes last = counting(5000);

    check(vke::writeCacheFile(path, makeEntry(s_key, { first, {}, last }), {}) == CacheWriteResult::written, "writes");
    check(fileCount(directory) == 1, "one file");

    std::optional<CacheFileReader> reader = CacheFileReader::find(path, s_key);
    check(reader && reader->getInfo() == vke::CacheInfo { 1, 2, 3, 4 } && reader->getSectionCount() == 3 &&
          reader->getSectionBytes(0) == 300 && reader->getSectionBytes(1) == 0 && reader->getSectionBytes(2) == 5000,
          "reads what the entry says of itself");

    if (!reader)
    {
      return;
    }

    checkReading(*reader, first, last);
  }

  void checkOtherKeys(const std::filesystem::path& directory)
  {
    const auto path = directory / "entry";
    static_cast<void>(vke::writeCacheFile(path, makeEntry(s_key, { counting(10) }), {}));

    CacheKey other = s_key;
    other.stamp = 43;
    check(!CacheFileReader::find(path, other), "a stamp out of date is no entry");
    other = s_key;
    other.name = 1;
    check(!CacheFileReader::find(path, other), "nor is another name");
    other = s_key;
    other.kind = CacheKind::mipChain;
    check(!CacheFileReader::find(path, other), "nor another kind");
    check(!CacheFileReader::find(directory / "nothing", s_key), "nor a file that is not there");
    check(!CacheFileReader::find(directory, s_key), "nor a directory");
  }

  void checkDamage(const std::filesystem::path& directory)
  {
    const auto path = directory / "entry";
    static_cast<void>(vke::writeCacheFile(path, makeEntry(s_key, { counting(20), counting(50) }), {}));

    const Bytes whole = readFile(path);
    check(readEntry(path, s_key).has_value(), "the entry is fine before it is damaged");

    bool refused = true;

    for (size_t size = 0; size < whole.size(); ++size)
    {
      writeFile(path, Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size)));
      refused = refused && !readEntry(path, s_key);
    }

    check(refused, "a file cut off anywhere is no entry, an empty one included");

    refused = true;

    for (size_t at = 0; at < whole.size(); ++at)
    {
      for (const unsigned char flip : { 0x01, 0x80, 0xFF })
      {
        Bytes damaged = whole;
        damaged[at] ^= flip;
        writeFile(path, damaged);
        refused = refused && !readEntry(path, s_key);
      }
    }

    check(refused, "nor is one with any byte changed");

    Bytes longer = whole;
    longer.push_back(0);
    writeFile(path, longer);
    check(!readEntry(path, s_key), "nor one with more at its end");

    // Zeros, as a file has whose data never reached the disk
    writeFile(path, Bytes(whole.size()));
    check(!readEntry(path, s_key), "nor one of zeros");
  }

  // Headers that lie, with a hash that says they are right: sizes must be held to the file's even so
  void checkHostileHeaders(const std::filesystem::path& directory)
  {
    constexpr size_t versionAt = 8;
    constexpr size_t fileBytesAt = 48;
    constexpr size_t sectionCountAt = 56;
    constexpr size_t tableAt = 64;
    constexpr size_t hashAt = tableAt + 2 * 24;

    const auto path = directory / "entry";
    static_cast<void>(vke::writeCacheFile(path, makeEntry(s_key, { counting(20), counting(50) }), {}));
    const Bytes whole = readFile(path);

    const auto accepts = [&](const std::initializer_list<std::array<uint64_t, 3>> changes) {
      Bytes changed = whole;

      for (const auto& [at, value, size] : changes)
      {
        setNumber(changed, static_cast<size_t>(at), value, static_cast<size_t>(size));
      }

      setNumber(changed, hashAt, vke::Hash64().update(changed.data(), hashAt).digest(), 8);
      writeFile(path, changed);

      return readEntry(path, s_key).has_value();
    };

    check(accepts({}), "the hash is where the test thinks it is");
    check(!accepts({{ versionAt, vke::s_cacheFormatVersion + 1, 4 }}), "another version is no entry");
    check(!accepts({{ fileBytesAt, whole.size() + 1, 8 }}), "nor a size that is not the file's");
    check(!accepts({{ sectionCountAt, 0xFFFFFFFF, 4 }}) && !accepts({{ sectionCountAt, 33, 4 }}) &&
          !accepts({{ sectionCountAt, 1, 4 }}), "nor another number of sections");
    check(!accepts({{ tableAt + 8, 1ull << 62, 8 }}) && !accepts({{ tableAt + 32, ~0ull, 8 }}),
          "nor sections larger than the file");
    check(!accepts({{ tableAt + 8, 20 - 70ull, 8 }, { tableAt + 24, 120 - 50, 8 }}), "nor ones that wrap around");
    check(!accepts({{ tableAt, 0, 8 }}) && !accepts({{ tableAt + 24, 1ull << 40, 8 }}), "nor ones somewhere else");
    check(!accepts({{ tableAt + 8, 19, 8 }}), "nor ones with a gap");
  }

  void checkTemporaryFile(const std::filesystem::path& directory)
  {
    const auto path = directory / "target";
    writeFile(path, { 1 });

    {
      const vke::TemporaryFile file(path);
      check(file.getFile() != nullptr && std::fputc(2, file.getFile()) == 2, "a temporary file can be written");
      check(fileCount(directory) == 2, "and is beside its target");
    }

    check(fileCount(directory) == 1 && readFile(path) == Bytes { 1 }, "given up, it is gone and the target as it was");

    {
      vke::TemporaryFile file(path);
      static_cast<void>(std::fputc(2, file.getFile()));
      check(!file.commit(), "it does not take the place before it is finished");
      check(file.finish() && file.commit(), "but then");
    }

    check(fileCount(directory) == 1 && readFile(path) == Bytes { 2 }, "and is all there is");

    std::filesystem::remove(path);
    std::filesystem::create_directory(path);
    check(vke::writeCacheFile(path, makeEntry(s_key, { counting(10) }), {}) == CacheWriteResult::dropped,
          "a directory in the place of an entry stays");
    check(fileCount(directory) == 1 && std::filesystem::is_directory(path), "and nothing is left beside it");

    writeFile(directory / "taken", { 5 });
    check(!vke::createNewFile(directory / "taken") && readFile(directory / "taken") == Bytes { 5 },
          "a new file never takes the place of one");
    std::filesystem::remove(directory / "taken");
    check(!vke::RegularFile::find(directory), "a directory is no file to read");

    const vke::CancellationToken cancelled;
    cancelled.cancel();
    check(vke::writeCacheFile(directory / "other", makeEntry(s_key, { counting(10) }), cancelled) ==
          CacheWriteResult::dropped && fileCount(directory) == 1, "a cancelled write leaves nothing");
    check(vke::writeCacheFile(directory / "missing" / "entry", makeEntry(s_key, {}), {}) == CacheWriteResult::failed,
          "one into no directory fails");
  }

  void checkStore(const std::filesystem::path& directory)
  {
    vke::JobPool pool(2);
    const auto cache = openCache(directory / "a" / "b", pool);

    check(cache && !cache->find(s_key), "a new cache is empty, its directory created");
    cache->write(makeEntry(s_key, { counting(1000) }));
    check(waitForCache(*cache) && readEntry(cache->pathOf(s_key), s_key) == counting(1000), "it stores an entry");

    const auto old = std::filesystem::file_time_type::clock::now() - std::chrono::hours(100);
    std::filesystem::last_write_time(cache->pathOf(s_key), old);
    cache->countHit(s_key, 1000);
    check(waitForCache(*cache) && std::filesystem::last_write_time(cache->pathOf(s_key)) > old + std::chrono::hours(99),
          "one that is used counts as new");

    CacheKey newer = s_key;
    newer.stamp = 43;
    cache->write(makeEntry(newer, { counting(10) }));
    check(waitForCache(*cache) && !cache->find(s_key) && cache->find(newer) && fileCount(directory / "a" / "b") == 1,
          "one of a changed source takes the place of the old one");

    const vke::CacheStatistics statistics = cache->getStatistics();
    check(statistics.hits == 1 && statistics.bytesRead == 1000, "it counts what is found");
    check(statistics.misses == 2 && statistics.entriesWritten == 2 && statistics.bytesWritten > 1010, "what is stored");
    check(statistics.entriesDropped == 0, "and what is not");

    cache->cancel();
  }

  // Keeps the only worker of a pool until it goes, so that whatever is submitted waits
  class BusyWorker {
  public:
    explicit BusyWorker(vke::JobPool& pool)
    {
      pool.submit(vke::Job([release = m_release] {
        while (!release.isCancelled())
        {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
      }), 1);
    }

    ~BusyWorker()
    {
      m_release.cancel();
    }

    BusyWorker(const BusyWorker&) = delete;
    BusyWorker& operator=(const BusyWorker&) = delete;

  private:
    vke::CancellationToken m_release;
  };

  void checkWaitingWrites(const std::filesystem::path& directory)
  {
    vke::JobPool pool(1);
    const auto cache = openCache(directory, pool);
    CacheKey newer = s_key;
    newer.stamp = 43;

    {
      const BusyWorker busy(pool);
      cache->write(makeEntry(s_key, { counting(10) }));
      cache->write(makeEntry(s_key, { counting(10) }));
      check(cache->getStatistics().entriesDropped == 0, "what waits already is not written twice");
      cache->write(makeEntry(newer, { counting(20) }));
    }

    check(waitForCache(*cache) && readEntry(cache->pathOf(newer), newer) == counting(20),
          "a newer state takes the place of one that waits");
    check(cache->getStatistics().entriesWritten == 1 && cache->getStatistics().entriesDropped == 1,
          "which is not written");

    cache->write(makeEntry(s_key, { counting(10) }));
    check(waitForCache(*cache) && cache->find(s_key), "one that is not there any more can be written again");

    {
      const BusyWorker busy(pool);
      cache->write(makeEntry(newer, { counting(20) }));
      check(cache->getStatistics().busy, "a cache with something to write is busy");
      cache->cancel();
      check(!cache->getStatistics().busy, "but not once it was cancelled, though its job never ran");
    }
  }

  // What a caller learns of its write, whichever way the entry goes
  void checkReceipts(const std::filesystem::path& directory)
  {
    using State = vke::CacheReceipt::State;

    vke::JobPool pool(1);
    const auto cache = openCache(directory, pool);
    CacheKey newer = s_key;
    newer.stamp = 43;

    std::array<std::shared_ptr<vke::CacheReceipt>, 6> receipts;
    std::ranges::generate(receipts, [] { return std::make_shared<vke::CacheReceipt>(); });

    {
      const BusyWorker busy(pool);
      cache->write(makeEntry(s_key, { counting(10) }), receipts[0]);
      check(receipts[0]->getState() == State::waiting, "an entry that waits is not stored yet");
      cache->write(makeEntry(newer, { counting(20) }), receipts[1]);
      check(receipts[0]->getState() == State::dropped, "one that another takes the place of never is");
      cache->write(makeEntry(newer, { counting(20) }), receipts[2]);
      check(receipts[2]->getState() == State::waiting, "the same again waits with the first");
    }

    check(waitForCache(*cache), "the cache comes to rest");
    check(receipts[1]->getState() == State::stored, "an entry that is written is stored");
    check(receipts[2]->getState() == State::stored, "for everyone who asked");

    {
      const BusyWorker busy(pool);
      cache->write(makeEntry(s_key, { counting(10) }), receipts[3]);
      cache->clear();
      check(receipts[3]->getState() == State::dropped, "what a clear drops is not");
      cache->write(makeEntry(s_key, { counting(10) }), receipts[4]);
      cache->cancel();
      check(receipts[4]->getState() == State::dropped, "nor what waits when the cache is cancelled");
    }

    cache->write(makeEntry(s_key, { counting(10) }), receipts[5]);
    check(receipts[5]->getState() == State::dropped, "nor what comes later");
  }

  // Whoever waits until the cache is not busy must find everything done, not only one of its jobs
  void checkBusy(const std::filesystem::path& directory)
  {
    constexpr uint64_t writes = 300;

    vke::JobPool pool(1);
    const auto cache = openCache(directory, pool);

    for (uint64_t i = 0; i < writes; ++i)
    {
      cache->write(makeEntry(numberedKey(i), { counting(10) }));
    }

    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    vke::CacheStatistics statistics = cache->getStatistics();

    // Without a pause, so that it looks between any two jobs
    while (statistics.busy && std::chrono::steady_clock::now() < end)
    {
      statistics = cache->getStatistics();
    }

    check(!statistics.busy && statistics.entriesWritten == writes, "a cache is busy until everything is written");
    cache->cancel();
  }

  void checkLostDirectory(const std::filesystem::path& directory)
  {
    vke::JobPool pool(2);
    const auto cache = openCache(directory / "a" / "b", pool);
    CacheKey other = s_key;
    other.name = 5;

    cache->write(makeEntry(s_key, { counting(10) }));
    check(waitForCache(*cache) && cache->find(s_key), "an entry is stored");
    std::filesystem::remove_all(directory / "a");
    check(!cache->find(s_key), "a deleted directory has no entries");
    cache->write(makeEntry(s_key, { counting(10) }));
    check(waitForCache(*cache) && cache->find(s_key), "and is created again");

    // What cannot be a directory
    std::filesystem::remove_all(directory / "a");
    writeFile(directory / "a", {});
    cache->write(makeEntry(s_key, { counting(10) }));
    check(waitForCache(*cache) && cache->getStatistics().entriesDropped == 1, "a write that fails is dropped");
    cache->write(makeEntry(other, { counting(10) }));
    check(cache->getStatistics().entriesDropped == 1 && !cache->getStatistics().busy, "and is the last");
    check(!vke::DerivedDataCache::create(directory / "a" / "b", 1000, pool), "no cache without a directory");

    cache->cancel();
  }

#ifndef _WIN32
  // A pipe nobody writes to in the place of an entry: whoever opened or read it as a file would wait for ever
  void checkPipe(const std::filesystem::path& directory)
  {
    vke::JobPool pool(1);
    const auto cache = openCache(directory, pool);
    const auto path = cache->pathOf(s_key);

    if (mkfifo(path.c_str(), 0600) != 0)
    {
      return;
    }

    // Ends the process instead of hanging the suite
    alarm(20);
    check(!cache->find(s_key), "a pipe in the place of an entry is none, and is not waited for");
    alarm(0);

    cache->write(makeEntry(s_key, { counting(10) }));
    check(waitForCache(*cache) && cache->find(s_key), "and an entry takes its place");
    cache->cancel();
  }

  // Writes that stop halfway, as on a full disk
  void checkFullDisk(const std::filesystem::path& directory)
  {
    rlimit before {};
    getrlimit(RLIMIT_FSIZE, &before);
    std::signal(SIGXFSZ, SIG_IGN);

    const rlimit small { .rlim_cur = 64 * 1024, .rlim_max = before.rlim_max };
    vke::JobPool pool(1);
    const auto cache = openCache(directory, pool);
    static_cast<void>(waitForCache(*cache));

    setrlimit(RLIMIT_FSIZE, &small);
    cache->write(makeEntry(s_key, { counting(256 * 1024) }));
    const bool done = waitForCache(*cache);
    setrlimit(RLIMIT_FSIZE, &before);

    check(done && cache->getStatistics().entriesDropped == 1 && fileCount(directory) == 0,
          "a write that stops halfway leaves nothing");
    cache->cancel();
  }

  void checkReadOnlyDirectory(const std::filesystem::path& directory)
  {
    // The superuser may write anywhere
    if (geteuid() == 0)
    {
      return;
    }

    static_cast<void>(vke::writeCacheFile(directory / "0123456789abcdef.vkecache", makeEntry(s_key, { counting(9) }),
                                          {}));
    std::filesystem::permissions(directory, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);

    vke::JobPool pool(1);
    const auto cache = openCache(directory, pool);
    CacheKey other = s_key;
    other.name = 5;
    cache->write(makeEntry(other, { counting(10) }));

    check(waitForCache(*cache) && !cache->find(other) && cache->getStatistics().entriesDropped == 1,
          "a directory that is read only takes nothing");
    check(cache->find(s_key).has_value(), "but what is in it is read");
    cache->cancel();

    std::filesystem::permissions(directory, std::filesystem::perms::owner_all);
  }
#endif

  // Threads that write one entry with other content each while others read it, as processes on one directory do
  void checkConcurrentFiles(const std::filesystem::path& directory)
  {
    std::atomic<bool> stop = false;
    std::atomic<int> read = 0;
    std::atomic<int> mixed = 0;
    std::vector<std::thread> threads;
    const auto path = directory / "0123456789abcdef.vkecache";

    for (unsigned char writer = 1; writer <= 4; ++writer)
    {
      threads.emplace_back([&, writer] {
        for (int i = 0; i < 100; ++i)
        {
          static_cast<void>(vke::writeCacheFile(path, makeEntry(s_key, { Bytes(100'000, writer) }), {}));
        }
      });
    }

    for (int reader = 0; reader < 3; ++reader)
    {
      threads.emplace_back([&] {
        while (!stop)
        {
          if (const std::optional<Bytes> bytes = readEntry(path, s_key))
          {
            ++read;
            mixed += std::ranges::count(*bytes, bytes->front()) == 100'000 ? 0 : 1;
          }

          std::this_thread::yield();
        }
      });
    }

    for (size_t i = 0; i < threads.size(); ++i)
    {
      stop = i >= 4;
      threads[i].join();
    }

    check(read > 0 && mixed == 0, "what readers find is always one whole write");
    check(readEntry(path, s_key).has_value() && fileCount(directory) == 1, "and one is left, with nothing beside it");
  }

  // Two caches with pools of their own on one directory
  void checkSharedDirectory(const std::filesystem::path& directory)
  {
    vke::JobPool firstPool(2);
    vke::JobPool secondPool(2);
    const auto first = openCache(directory, firstPool);
    const auto second = openCache(directory, secondPool);

    for (uint64_t i = 0; i < 100; ++i)
    {
      const CacheKey key = numberedKey(i % 10);
      first->write(makeEntry(key, { counting(10'000) }));
      second->write(makeEntry(key, { counting(10'000) }));
    }

    bool whole = waitForCache(*first) && waitForCache(*second);

    for (uint64_t i = 0; i < 10; ++i)
    {
      const CacheKey key = numberedKey(i);
      whole = whole && readEntry(first->pathOf(key), key) == counting(10'000);
    }

    check(whole && fileCount(directory) == 10, "two caches share a directory");
    first->cancel();
    second->cancel();
  }

  void checkFolderNames()
  {
    check(vke::cacheFolderName("My_Game-1.2") == "My_Game-1.2", "an executable's cache has its name");

    std::vector<std::string> names;

    for (const std::filesystem::path& name : { std::filesystem::path(u8"\u00fc"), std::filesystem::path(u8"\u65e5"),
                                               std::filesystem::path("a b"), std::filesystem::path("ab "),
                                               std::filesystem::path(".."), std::filesystem::path("."),
                                               std::filesystem::path(".ab"), std::filesystem::path("ab."),
                                               std::filesystem::path(std::string(65, 'a')),
                                               std::filesystem::path(std::string(66, 'a')), std::filesystem::path() })
    {
      names.push_back(vke::cacheFolderName(name));
    }

    check(names[0] == vke::cacheFolderName(std::filesystem::path(u8"\u00fc")), "the same one every time");
    check(std::ranges::all_of(names, [](const std::string& name) {
      return name.starts_with("app-") && name.size() <= 90 && name.back() != '.' &&
             std::ranges::all_of(name, [](const char c) { return c > ' ' && c < 127 && c != '/' && c != '\\'; });
    }), "one that would not do as a directory's has one that does");

    std::ranges::sort(names);
    check(std::ranges::adjacent_find(names) == names.end(), "and each another");
  }

  // Of this process only, or removes it for null. Not put back: nothing else here asks for these.
  void setVariable(const char* name,
                   const char* value)
  {
#ifdef _WIN32
    // An empty value removes it
    static_cast<void>(_putenv_s(name, value != nullptr ? value : ""));
#else
    static_cast<void>(value != nullptr ? setenv(name, value, 1) : unsetenv(name));
#endif
  }

  // Only this process's variables change, and nothing is created. The executable is called derivedDataCache.
  void checkDefaultDirectory()
  {
#ifdef _WIN32
    const std::filesystem::path end = std::filesystem::path("VulkanEngine") / "DerivedData" / "derivedDataCache";

    const auto with = [](const char* value) {
      setVariable("LOCALAPPDATA", value);

      return vke::defaultCacheDirectory();
    };

    check(with("C:\\Users\\someone\\AppData\\Local") == "C:\\Users\\someone\\AppData\\Local" / end,
          "the cache is in the user's directory, one for each executable");
    check(with(nullptr).empty() && with("somewhere\\else").empty(), "there is none without one or with a relative one");
#elif !defined(__APPLE__)
    const std::filesystem::path end = std::filesystem::path("VulkanEngine") / "DerivedData" /
                                      vke::cacheFolderName(std::filesystem::read_symlink("/proc/self/exe").filename());

    const auto with = [](const char* caches, const char* home) {
      setVariable("XDG_CACHE_HOME", caches);
      setVariable("HOME", home);

      return vke::defaultCacheDirectory();
    };

    check(with("/caches", "/home/someone") == "/caches" / end, "the cache is where the system wants caches");
    check(with(nullptr, "/home/someone") == "/home/someone/.cache" / end, "or in the user's directory");
    check(with("caches", "/home/someone") == "/home/someone/.cache" / end && with("", "/home/someone") ==
          "/home/someone/.cache" / end, "a relative place for caches counts as none");
    check(with(nullptr, nullptr).empty() && with("caches", "home").empty(), "there is no cache without either");
#else
    const auto with = [](const char* home) {
      setVariable("HOME", home);

      return vke::defaultCacheDirectory();
    };

    check(with("/Users/someone").string().starts_with("/Users/someone/Library/Caches/VulkanEngine/DerivedData/"),
          "the cache is where the system wants caches");
    check(with(nullptr).empty() && with("home").empty(), "there is none without one or with a relative one");
#endif
  }

  void checkCreatedDirectories(const std::filesystem::path& directory)
  {
    const auto created = directory / "one" / "two";
    const bool wasCreated = vke::createCacheDirectory(created);
    const bool wasFound = vke::createCacheDirectory(created);
    check(wasCreated && wasFound && std::filesystem::is_directory(created),
          "a directory is created with those it is in, or found");
    writeFile(directory / "file", { 1 });
    check(!vke::createCacheDirectory(directory / "file") && !vke::createCacheDirectory(directory / "file" / "one"),
          "but not in the place of a file or in one");

#ifndef _WIN32
    using std::filesystem::perms;

    std::filesystem::create_directory(directory / "others");

    // What the process leaves of a directory that asks for every right. When that is nothing for others, the check
    // below cannot tell whether the cache asked for no more.
    const auto left = std::filesystem::status(directory / "others").permissions();

    if ((left & (perms::group_all | perms::others_all)) == perms::none)
    {
      std::cout << "New directories are their owner's only here anyway: what the cache asks for is not checked\n";
    }

    const auto rights = perms::owner_all | perms::group_read | perms::group_exec | perms::others_read |
                        perms::others_exec;
    std::filesystem::permissions(directory / "others", rights);
    check(vke::createCacheDirectory(directory / "others" / "mine" / "too"), "one is created in another's");

    check(std::filesystem::status(directory / "others").permissions() == rights &&
          std::filesystem::status(directory / "others" / "mine").permissions() == perms::owner_all &&
          std::filesystem::status(directory / "others" / "mine" / "too").permissions() == perms::owner_all,
          "what is created is for its owner only, and what was there stays as it was");
#endif
  }

  // A pool that goes while entries wait and one is written
  void checkTeardown(const std::filesystem::path& directory)
  {
    bool valid = true;

    for (int run = 0; run < 10; ++run)
    {
      {
        vke::JobPool pool(2);
        const auto cache = openCache(directory, pool);

        for (uint64_t i = 0; i < 20; ++i)
        {
          cache->write(makeEntry({ .kind = CacheKind::mipChain, .name = i, .stamp = static_cast<uint64_t>(run) },
                                 { Bytes(6'000'000, 7) }));
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(run * 3));
        cache->cancel();
      }

      for (const auto& file : std::filesystem::directory_iterator(directory))
      {
        const uint64_t name = std::stoull(file.path().stem().string(), nullptr, 16);
        bool whole = false;

        for (int stamp = 0; stamp <= run; ++stamp)
        {
          whole = whole || readEntry(file.path(), { .kind = CacheKind::mipChain, .name = name,
                                                    .stamp = static_cast<uint64_t>(stamp) });
        }

        valid = valid && file.path().extension() == ".vkecache" && whole;
      }
    }

    check(valid, "a teardown leaves whole entries only");
  }

  vke::StoredEntry storedEntry(const uint64_t bytes,
                               const int age)
  {
    return {
      .path = std::to_string(age),
      .bytes = bytes,
      .lastUse = std::filesystem::file_time_type::clock::now() - std::chrono::hours(age)
    };
  }

  void checkEviction(const std::filesystem::path& directory)
  {
    std::vector<vke::StoredEntry> entries { storedEntry(100, 1), storedEntry(300, 4), storedEntry(200, 3),
                                            storedEntry(50, 2) };

    check(vke::chooseEvictions(entries, 650) == 0, "nothing goes while everything fits");
    check(vke::chooseEvictions(entries, 649) == 1 && entries.front().path == "4", "the oldest goes first");
    check(vke::chooseEvictions(entries, 360) == 2 && entries[1].path == "3", "until a tenth is free");
    check(vke::chooseEvictions(entries, 0) == 4 && vke::chooseEvictions({}, 0) == 0, "all of them if need be");

    writeFile(directory / "notes.txt", Bytes(50'000));
    writeFile(directory / "0123456789abcdef.txt", Bytes(50'000));
    std::filesystem::create_directory(directory / "fedcba9876543210.vkecache");
    writeFile(directory / "0123456789abcdef.vkecache.1-2.tmp", Bytes(10));
    writeFile(directory / "0123456789abcdef.vkecache.3-4.tmp", Bytes(10));
    std::filesystem::last_write_time(directory / "0123456789abcdef.vkecache.1-2.tmp",
                                     std::filesystem::file_time_type::clock::now() - std::chrono::hours(2));

    vke::JobPool pool(1);
    const auto cache = openCache(directory, pool, 0);

    check(waitForCache(*cache) && fileCount(directory) == 4 &&
          !std::filesystem::exists(directory / "0123456789abcdef.vkecache.1-2.tmp"),
          "of what is not an entry, only a write that was abandoned goes");
    cache->cancel();
  }

  uint64_t entryBytes(const std::filesystem::path& directory)
  {
    uint64_t bytes = 0;

    for (const auto& file : std::filesystem::directory_iterator(directory))
    {
      bytes += file.file_size();
    }

    return bytes;
  }

  void checkLimit(const std::filesystem::path& directory)
  {
    constexpr uint64_t maxBytes = 100'000;

    vke::JobPool pool(1);
    const auto cache = openCache(directory, pool, maxBytes);
    bool bounded = true;

    for (uint64_t i = 0; i < 30; ++i)
    {
      cache->write(makeEntry(numberedKey(i), { Bytes(10'000) }));
      static_cast<void>(waitForCache(*cache));

      // Used all the time, and so never the one unused for longest
      cache->countHit(numberedKey(0), 0);
      static_cast<void>(waitForCache(*cache));

      bounded = bounded && entryBytes(directory) <= maxBytes;
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    check(bounded, "the entries never take more than they may");
    check(cache->find(numberedKey(29)) && cache->find(numberedKey(28)) && !cache->find(numberedKey(1)),
          "the newest are kept");
    check(cache->find(numberedKey(0)).has_value(), "and one that is used");
    check(cache->getStatistics().entriesEvicted >= 20, "evictions are counted");
    cache->write(makeEntry(numberedKey(99), { Bytes(200'000) }));
    check(waitForCache(*cache) && !cache->find(numberedKey(99)) && cache->find(numberedKey(29)),
          "an entry larger than the cache does not empty it");
    cache->cancel();

    // A smaller limit holds from the start
    const auto smaller = openCache(directory, pool, 25'000);
    check(waitForCache(*smaller) && smaller->find(numberedKey(29)) && !smaller->find(numberedKey(27)),
          "a new cache trims what is there");
    smaller->cancel();
  }

  void checkReserve(const std::filesystem::path& directory)
  {
    constexpr uint64_t gibibyte = 1ull << 30;

    check(vke::reservedDiskBytes(0) == gibibyte && vke::reservedDiskBytes(100 * gibibyte) == 5 * gibibyte &&
          vke::reservedDiskBytes(4000 * gibibyte) == 16 * gibibyte, "a share of the disk stays free, within limits");

    static_cast<void>(vke::writeCacheFile(directory / "0123456789abcdef.vkecache", makeEntry(s_key, { counting(9) }),
                                          {}));

    vke::JobPool pool(1);
    // More than any disk has
    const auto cache = vke::DerivedDataCache::create(directory, gibibyte, pool, 1ull << 62);
    const auto receipt = std::make_shared<vke::CacheReceipt>();
    cache->write(makeEntry(numberedKey(1), { counting(10) }), receipt);
    cache->write(makeEntry(numberedKey(2), { counting(10) }));
    check(waitForCache(*cache) && cache->getStatistics().entriesDropped == 2 && fileCount(directory) == 1,
          "nothing is written to a disk that is nearly full");
    check(receipt->getState() == vke::CacheReceipt::State::dropped, "and its caller learns of it");
    check(cache->find(s_key).has_value(), "but what is there is read");
    cache->cancel();
  }

  void checkClear(const std::filesystem::path& directory)
  {
    writeFile(directory / "notes.txt", Bytes(10));

    vke::JobPool pool(1);
    const auto cache = openCache(directory, pool);
    cache->write(makeEntry(numberedKey(1), { counting(10) }));
    cache->write(makeEntry(numberedKey(2), { counting(10) }));
    check(waitForCache(*cache) && fileCount(directory) == 3, "there is something to clear");

    {
      const BusyWorker busy(pool);
      cache->write(makeEntry(numberedKey(3), { counting(10) }));
      cache->clear();
      check(!cache->find(numberedKey(1)) && cache->getStatistics().busy && fileCount(directory) == 3,
            "nothing is found once it is cleared, though that is done later");
      cache->write(makeEntry(numberedKey(2), { counting(20) }));
    }

    check(waitForCache(*cache) && fileCount(directory) == 2 && std::filesystem::exists(directory / "notes.txt") &&
          readEntry(cache->pathOf(numberedKey(2)), numberedKey(2)) == counting(20) && cache->find(numberedKey(2)),
          "only what was written since and others' files are left");
    check(cache->getStatistics().entriesDropped == 1 && cache->getStatistics().entriesEvicted == 0,
          "what waited to be written was dropped");
    cache->cancel();
    cache->clear();
    check(!cache->getStatistics().busy && fileCount(directory) == 2, "a cancelled cache clears nothing");
  }

  // Reads the twenty entries over and over. Returns whether every one that was there was whole.
  bool readUntil(const vke::DerivedDataCache& cache,
                 const Bytes& expected,
                 const std::atomic<bool>& stop)
  {
    bool whole = true;
    Bytes bytes(expected.size());

    for (uint64_t i = 0; !stop; ++i)
    {
      if (std::optional<CacheFileReader> entry = cache.find(numberedKey(i % 20)))
      {
        whole = whole && entry->readSections(0, 1, bytes.data()) && bytes == expected;
      }

      std::this_thread::yield();
    }

    return whole;
  }

  // Clearing while entries are written and read: whatever is read is whole, and in the end nothing old is left
  void checkClearInUse(const std::filesystem::path& directory)
  {
    vke::JobPool pool(2);
    const auto cache = openCache(directory, pool);
    const Bytes content(50'000, 7);
    std::atomic<bool> stop = false;
    std::atomic<int> damaged = 0;
    std::vector<std::thread> threads;

    for (int reader = 0; reader < 2; ++reader)
    {
      threads.emplace_back([&] {
        damaged += readUntil(*cache, content, stop) ? 0 : 1;
      });
    }

    for (uint64_t i = 0; i < 400; ++i)
    {
      cache->write(makeEntry(numberedKey(i % 20), { content }));

      if (i % 50 == 49)
      {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        cache->clear();
      }
    }

    const bool done = waitForCache(*cache);
    stop = true;

    for (std::thread& thread : threads)
    {
      thread.join();
    }

    cache->clear();
    check(done && damaged == 0 && waitForCache(*cache) && std::filesystem::is_empty(directory),
          "a cache can be cleared while it is used");
    cache->cancel();
  }

  // What the listing at startup costs, which a pool of one worker cannot do other jobs during
  void timeListing()
  {
    const TestDirectory directory("timeListing");

    for (uint64_t i = 0; i < 5000; ++i)
    {
      writeFile(directory.cachePath() / (vke::toHexadecimal(i) + ".vkecache"), Bytes(100));
    }

    std::cout << "5000 entries: listed in " << bestOf(5, [&] {
      vke::JobPool pool(1);
      const auto cache = openCache(directory.cachePath(), pool);

      while (cache->getStatistics().busy)
      {
        std::this_thread::yield();
      }

      cache->cancel();
    }) << " ms\n";
  }

  void time()
  {
    const TestDirectory directory("time");
    const auto path = directory.cachePath() / "entry";
    // The levels of a 4096 x 4096 texture
    const Bytes bytes(4096ull * 4096 * 16 / 3, 3);
    uint64_t hashes = 0;

    std::cout << bytes.size() / (1024 * 1024) << " MiB: hash " << bestOf(7, [&] {
      hashes += vke::Hash64().update(bytes.data(), bytes.size()).digest();
    }) << " ms, write " << bestOf(7, [&] {
      static_cast<void>(vke::writeCacheFile(path, makeEntry(s_key, { bytes }), {}));
    }) << " ms, read " << bestOf(7, [&] {
      static_cast<void>(readEntry(path, s_key));
    }) << " ms (" << (hashes != 0 ? "whole" : "empty") << ")\n";

    timeListing();
    timeMipCache();
    timeLodCache();
  }

  void runChecks()
  {
    const auto inDirectory = [](const std::string& name, void (*checks)(const std::filesystem::path&)) {
      const TestDirectory directory(name);
      checks(directory.cachePath());
    };

    checkHash();
    checkFolderNames();
    checkDefaultDirectory();
    inDirectory("createdDirectories", checkCreatedDirectories);
    inDirectory("roundTrip", checkRoundTrip);
    inDirectory("otherKeys", checkOtherKeys);
    inDirectory("damage", checkDamage);
    inDirectory("hostileHeaders", checkHostileHeaders);
    inDirectory("temporaryFile", checkTemporaryFile);
    inDirectory("store", checkStore);
    inDirectory("waitingWrites", checkWaitingWrites);
    inDirectory("receipts", checkReceipts);
    inDirectory("busy", checkBusy);
    inDirectory("lostDirectory", checkLostDirectory);
#ifndef _WIN32
    inDirectory("pipe", checkPipe);
    inDirectory("fullDisk", checkFullDisk);
    inDirectory("readOnly", checkReadOnlyDirectory);
#endif
    inDirectory("concurrentFiles", checkConcurrentFiles);
    inDirectory("sharedDirectory", checkSharedDirectory);
    inDirectory("teardown", checkTeardown);
    inDirectory("eviction", checkEviction);
    inDirectory("limit", checkLimit);
    inDirectory("reserve", checkReserve);
    inDirectory("clear", checkClear);
    inDirectory("clearInUse", checkClearInUse);
    checkMipCache();
    checkLodCache();
  }

} // namespace

void check(const bool condition,
           const std::string& name)
{
  ++g_checks;

  if (!condition)
  {
    ++g_failures;
    std::cout << "FAIL: " << name << std::endl;
  }
}

TestDirectory::TestDirectory(const std::string& name)
{
  static const std::string run = std::to_string(std::random_device {}());

  m_path = std::filesystem::temp_directory_path() / ("vke-derivedDataCache-" + run) / name;
  std::filesystem::create_directories(cachePath());
}

TestDirectory::~TestDirectory()
{
  std::error_code ignored;
  std::filesystem::remove_all(m_path, ignored);
  // Once it is empty
  std::filesystem::remove(m_path.parent_path(), ignored);
}

const std::filesystem::path& TestDirectory::path() const
{
  return m_path;
}

std::filesystem::path TestDirectory::cachePath() const
{
  return m_path / std::filesystem::path(u8"cache \u00fc\u65e5");
}

Bytes readFile(const std::filesystem::path& path)
{
  std::ifstream file(path, std::ios::binary);

  return { std::istreambuf_iterator<char>(file), {} };
}

void writeFile(const std::filesystem::path& path,
               const Bytes& bytes)
{
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void setNumber(Bytes& bytes,
               const size_t at,
               const uint64_t value,
               const size_t size)
{
  for (size_t i = 0; i < size; ++i)
  {
    bytes[at + i] = static_cast<unsigned char>(value >> (8 * i));
  }
}

bool waitForCache(const vke::DerivedDataCache& cache)
{
  for (int i = 0; i < 20'000 && cache.getStatistics().busy; ++i)
  {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }

  return !cache.getStatistics().busy;
}

std::shared_ptr<vke::DerivedDataCache> openCache(const std::filesystem::path& directory,
                                                 vke::JobPool& pool,
                                                 const uint64_t maxBytes)
{
  // However full the disk is that the tests run on
  auto cache = vke::DerivedDataCache::create(directory, maxBytes, pool, 0);

  if (!cache)
  {
    throw std::runtime_error("the test has no cache");
  }

  return cache;
}

int main(const int argc,
         char** argv)
{
  try
  {
    if (argc == 2 && std::string_view(argv[1]) == "--time")
    {
      time();
      return 0;
    }

    runChecks();
    std::cout << g_checks << " checks, " << g_failures << " failures\n";

    return g_failures == 0 ? 0 : 1;
  }
  catch (const std::exception& e)
  {
    std::cout << "FAIL: " << e.what() << '\n';
    return 1;
  }
}
