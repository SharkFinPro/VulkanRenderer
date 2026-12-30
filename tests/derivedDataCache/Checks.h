#ifndef VKE_DERIVEDDATACACHE_CHECKS_H
#define VKE_DERIVEDDATACACHE_CHECKS_H

#include "source/components/assets/cache/DerivedDataCache.h"
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using Bytes = std::vector<unsigned char>;

void check(bool condition,
           const std::string& name);

// An empty directory of the running test, deleted when this goes
class TestDirectory {
public:
  explicit TestDirectory(const std::string& name);

  ~TestDirectory();

  TestDirectory(const TestDirectory&) = delete;
  TestDirectory& operator=(const TestDirectory&) = delete;

  // For source files, whose paths the engine takes as narrow strings
  [[nodiscard]] const std::filesystem::path& path() const;

  // A directory in it for caches. Not only ASCII, as a user's name need not be either.
  [[nodiscard]] std::filesystem::path cachePath() const;

private:
  std::filesystem::path m_path;
};

[[nodiscard]] Bytes readFile(const std::filesystem::path& path);

void writeFile(const std::filesystem::path& path,
               const Bytes& bytes);

// Writes a number of size bytes as entries store it
void setNumber(Bytes& bytes,
               size_t at,
               uint64_t value,
               size_t size);

// Waits until the cache has nothing to do. Returns false after some seconds.
[[nodiscard]] bool waitForCache(const vke::DerivedDataCache& cache);

// A cache with room for everything a test writes
[[nodiscard]] std::shared_ptr<vke::DerivedDataCache> openCache(const std::filesystem::path& directory,
                                                               vke::JobPool& pool,
                                                               uint64_t maxBytes = 1ull << 30);

// The milliseconds of the fastest of some runs
template <typename F>
[[nodiscard]] double bestOf(const int runs,
                            F&& run)
{
  double best = 1e9;

  for (int i = 0; i < runs; ++i)
  {
    const auto start = std::chrono::steady_clock::now();
    run();
    best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
  }

  return best;
}

// The mip levels of textures in the cache, and what finding them costs beside making them
void checkMipCache();
void timeMipCache();

// The same for the levels of detail of models
void checkLodCache();
void timeLodCache();

#endif //VKE_DERIVEDDATACACHE_CHECKS_H
