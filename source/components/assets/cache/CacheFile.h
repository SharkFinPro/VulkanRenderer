#ifndef VKE_CACHEFILE_H
#define VKE_CACHEFILE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace vke {

  class CancellationToken;

  // One entry of the derived data cache as a file. Engine independent: checked by the derivedDataCache headless test.
  //
  // The layout, every number little endian and without padding between them:
  //   magic (8 bytes), format version (u32), kind (u32), name (u64), stamp (u64), info (4 x u32), file bytes (u64),
  //   section count (u32), zero (u32)
  //   per section: offset from the start of the file (u64), bytes (u64), Hash64 of them (u64)
  //   Hash64 of everything before it (u64)
  //   the sections, each right after the one before
  //
  // Reading trusts none of it: anything that does not add up to the file's real size, or whose hash is another, makes
  // the file no entry. So nothing is allocated or read for a size the file does not have.

  inline constexpr uint32_t s_cacheFormatVersion = 1;

  inline constexpr size_t s_maxCacheSections = 32;

  // What an entry holds, and so what its info and sections mean
  enum class CacheKind : uint32_t {
    mipChain = 1,
    modelLods = 2
  };

  struct CacheKey {
    CacheKind kind = CacheKind::mipChain;
    // Which data it is: the entry's file name. The same data made from a source that changed replaces it.
    uint64_t name = 0;
    // What the data was made from and how. An entry with another stamp is out of date.
    uint64_t stamp = 0;

    bool operator==(const CacheKey&) const = default;
  };

  using CacheInfo = std::array<uint32_t, 4>;

  // Data to store. Read on another thread, so the owner keeps what the sections point at alive and nothing changes it.
  struct CacheEntry {
    CacheKey key;
    CacheInfo info {};
    std::vector<std::span<const unsigned char>> sections;
    std::shared_ptr<const void> owner;

    // Of its file
    [[nodiscard]] uint64_t byteCount() const;
  };

  struct FileCloser {
    void operator()(std::FILE* file) const
    {
      std::fclose(file);
    }
  };

  using FileHandle = std::unique_ptr<std::FILE, FileCloser>;

  // An entry's file, open for as long as this lives: one that replaces it meanwhile is not seen.
  class CacheFileReader {
  public:
    // Nothing unless the file is a whole entry of the key as far as its header tells
    [[nodiscard]] static std::optional<CacheFileReader> open(const std::filesystem::path& path,
                                                             const CacheKey& key);

    [[nodiscard]] const CacheInfo& getInfo() const;

    [[nodiscard]] size_t getSectionCount() const;

    // At most the size of the file
    [[nodiscard]] uint64_t getSectionBytes(size_t section) const;

    // Reads count sections from first on into destination, one after another, in one go and nothing else of the file.
    // Returns false when they cannot be read or are not what was written; destination holds anything then.
    [[nodiscard]] bool read(size_t first,
                            size_t count,
                            void* destination);

    // So far, the header included
    [[nodiscard]] uint64_t getBytesRead() const;

  private:
    struct Section {
      uint64_t offset = 0;
      uint64_t bytes = 0;
      uint64_t hash = 0;
    };

    FileHandle m_file;
    CacheInfo m_info {};
    std::vector<Section> m_sections;
    uint64_t m_bytesRead = 0;

    CacheFileReader() = default;

    [[nodiscard]] bool readHeader(const CacheKey& key);

    [[nodiscard]] bool readSectionTable(const unsigned char* table,
                                        size_t count,
                                        uint64_t fileBytes);
  };

  // A file beside the one it is to become, which nobody sees under that name before all of it is there. Goes unless it
  // was committed.
  class TemporaryFile {
  public:
    explicit TemporaryFile(const std::filesystem::path& target);

    ~TemporaryFile();

    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;

    // Null when it could not be created
    [[nodiscard]] std::FILE* getFile() const;

    // Whether everything written reached the file. Nothing may be written after.
    [[nodiscard]] bool finish();

    // Takes the target's place, whether or not there is one, in one step. After finish.
    [[nodiscard]] bool commit();

    static constexpr const char* s_extension = ".tmp";

  private:
    std::filesystem::path m_target;
    std::filesystem::path m_path;
    FileHandle m_file;
    bool m_exists = false;
  };

  enum class CacheWriteResult : uint8_t {
    written,
    // Cancelled, or something keeps the file from being replaced, such as a reader on Windows
    dropped,
    // The directory cannot be written to, or is full
    failed
  };

  // Leaves the entry's file as it was unless all of the new one was written. Threads and processes may write the same
  // one at once: the last wins.
  [[nodiscard]] CacheWriteResult writeCacheFile(const std::filesystem::path& path,
                                                const CacheEntry& entry,
                                                const CancellationToken& cancellation);

} // namespace vke

#endif //VKE_CACHEFILE_H
