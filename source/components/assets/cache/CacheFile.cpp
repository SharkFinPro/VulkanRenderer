#include "CacheFile.h"
#include "utilities/Hash64.h"
#include "utilities/JobPool.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <random>
#include <string>
#include <system_error>
#include <utility>

namespace vke {

  namespace {

    // The line ends show a file that was copied as text
    constexpr std::array<unsigned char, 8> s_magic { 'V', 'K', 'E', 'D', '\r', '\n', 0x1a, '\n' };

    constexpr size_t s_fixedBytes = 64;
    constexpr size_t s_sectionBytes = 24;
    constexpr size_t s_hashBytes = 8;

    // Where the fields after the magic are
    constexpr size_t s_versionAt = 8;
    constexpr size_t s_kindAt = 12;
    constexpr size_t s_nameAt = 16;
    constexpr size_t s_stampAt = 24;
    constexpr size_t s_infoAt = 32;
    constexpr size_t s_fileBytesAt = 48;
    constexpr size_t s_sectionCountAt = 56;

    // Hashed or written between looks at the cancellation
    constexpr size_t s_stepBytes = 4 * 1024 * 1024;

    constexpr size_t headerBytes(const size_t sectionCount)
    {
      return s_fixedBytes + sectionCount * s_sectionBytes + s_hashBytes;
    }

    template <typename T>
    T readNumber(const unsigned char* bytes)
    {
      T value = 0;

      for (size_t i = 0; i < sizeof(T); ++i)
      {
        value = static_cast<T>(value | static_cast<T>(bytes[i]) << (8 * i));
      }

      return value;
    }

    template <typename T>
    void appendNumber(std::vector<unsigned char>& bytes,
                      const T value)
    {
      for (size_t i = 0; i < sizeof(T); ++i)
      {
        bytes.push_back(static_cast<unsigned char>(value >> (8 * i)));
      }
    }

    uint64_t hashOf(const void* data,
                    const size_t size)
    {
      return Hash64().update(data, size).digest();
    }

    // Whether the start of a file is a whole header of this version. Then its numbers are what was written.
    bool isHeader(const std::span<const unsigned char> start)
    {
      if (start.size() < headerBytes(0) || std::memcmp(start.data(), s_magic.data(), s_magic.size()) != 0 ||
          readNumber<uint32_t>(&start[s_versionAt]) != s_cacheFormatVersion)
      {
        return false;
      }

      const size_t sectionCount = readNumber<uint32_t>(&start[s_sectionCountAt]);

      if (sectionCount > s_maxCacheSections || start.size() < headerBytes(sectionCount))
      {
        return false;
      }

      const size_t hashedBytes = headerBytes(sectionCount) - s_hashBytes;

      return readNumber<uint64_t>(&start[hashedBytes]) == hashOf(start.data(), hashedBytes);
    }

    // Calls step(span) for the bytes part by part. Returns false when one of them does or the token was cancelled.
    template <typename F>
    bool forEachStep(const std::span<const unsigned char> bytes,
                     const CancellationToken& cancellation,
                     F&& step)
    {
      for (size_t at = 0; at < bytes.size(); at += s_stepBytes)
      {
        if (cancellation.isCancelled() || !step(bytes.subspan(at, std::min(bytes.size() - at, s_stepBytes))))
        {
          return false;
        }
      }

      return true;
    }

    // Appends where each section is and its hash. Returns false when cancelled.
    bool appendSectionTable(std::vector<unsigned char>& header,
                            const CacheEntry& entry,
                            const CancellationToken& cancellation)
    {
      uint64_t offset = headerBytes(entry.sections.size());

      for (const std::span<const unsigned char> section : entry.sections)
      {
        Hash64 hash;

        if (!forEachStep(section, cancellation, [&hash](const std::span<const unsigned char> part) {
              hash.update(part.data(), part.size());
              return true;
            }))
        {
          return false;
        }

        appendNumber(header, offset);
        appendNumber(header, static_cast<uint64_t>(section.size()));
        appendNumber(header, hash.digest());

        offset += section.size();
      }

      return true;
    }

    // Empty when cancelled
    std::vector<unsigned char> makeHeader(const CacheEntry& entry,
                                          const CancellationToken& cancellation)
    {
      std::vector<unsigned char> header(s_magic.begin(), s_magic.end());

      appendNumber(header, s_cacheFormatVersion);
      appendNumber(header, static_cast<uint32_t>(entry.key.kind));
      appendNumber(header, entry.key.name);
      appendNumber(header, entry.key.stamp);

      for (const uint32_t value : entry.info)
      {
        appendNumber(header, value);
      }

      appendNumber(header, entry.byteCount());
      appendNumber(header, static_cast<uint32_t>(entry.sections.size()));
      appendNumber(header, uint32_t { 0 });

      if (!appendSectionTable(header, entry, cancellation))
      {
        return {};
      }

      appendNumber(header, hashOf(header.data(), header.size()));

      return header;
    }

    bool writeAll(std::FILE* file,
                  const std::span<const unsigned char> bytes,
                  const CancellationToken& cancellation)
    {
      return forEachStep(bytes, cancellation, [file](const std::span<const unsigned char> part) {
        return std::fwrite(part.data(), 1, part.size(), file) == part.size();
      });
    }

    bool writeEntry(std::FILE* file,
                    const CacheEntry& entry,
                    const CancellationToken& cancellation)
    {
      const std::vector<unsigned char> header = makeHeader(entry, cancellation);

      return !header.empty() && writeAll(file, header, cancellation) &&
             std::ranges::all_of(entry.sections, [&](const std::span<const unsigned char> section) {
               return writeAll(file, section, cancellation);
             });
    }

    // Another for each file, in this process and in others
    std::string uniqueSuffix()
    {
      std::random_device number;

      return "." + std::to_string(number()) + "-" + std::to_string(number()) + TemporaryFile::s_extension;
    }

  } // namespace

  uint64_t CacheEntry::byteCount() const
  {
    uint64_t bytes = headerBytes(sections.size());

    for (const std::span<const unsigned char> section : sections)
    {
      bytes += section.size();
    }

    return bytes;
  }

  CacheFileReader::CacheFileReader(RegularFile file)
    : m_file(std::move(file))
  {
  }

  std::optional<CacheFileReader> CacheFileReader::find(const std::filesystem::path& path,
                                                       const CacheKey& key)
  {
    std::optional<RegularFile> file = RegularFile::find(path);

    if (!file)
    {
      return std::nullopt;
    }

    std::optional reader { CacheFileReader(std::move(*file)) };

    if (!reader->readHeader(key))
    {
      reader.reset();
    }

    return reader;
  }

  bool CacheFileReader::readHeader(const CacheKey& key)
  {
    std::array<unsigned char, headerBytes(s_maxCacheSections)> header {};
    const uint64_t fileBytes = m_file.getSize();
    const auto available = static_cast<size_t>(std::min<uint64_t>(fileBytes, header.size()));
    const std::span<unsigned char> start = std::span(header).first(available);

    if (!m_file.readAt(0, start) || !isHeader(start))
    {
      return false;
    }

    m_bytesRead += available;

    const CacheKey stored {
      .kind = static_cast<CacheKind>(readNumber<uint32_t>(&header[s_kindAt])),
      .name = readNumber<uint64_t>(&header[s_nameAt]),
      .stamp = readNumber<uint64_t>(&header[s_stampAt])
    };

    for (size_t i = 0; i < m_info.size(); ++i)
    {
      m_info[i] = readNumber<uint32_t>(&header[s_infoAt + i * sizeof(uint32_t)]);
    }

    return stored == key && readNumber<uint64_t>(&header[s_fileBytesAt]) == fileBytes &&
           readSectionTable(&header[s_fixedBytes], readNumber<uint32_t>(&header[s_sectionCountAt]), fileBytes);
  }

  bool CacheFileReader::readSectionTable(const unsigned char* table,
                                         const size_t count,
                                         const uint64_t fileBytes)
  {
    uint64_t offset = headerBytes(count);

    for (size_t i = 0; i < count; ++i, table += s_sectionBytes)
    {
      const Section section {
        .offset = readNumber<uint64_t>(table),
        .bytes = readNumber<uint64_t>(table + 8),
        .hash = readNumber<uint64_t>(table + 16)
      };

      // The offset is within the file, so the difference does not wrap
      if (section.offset != offset || section.bytes > fileBytes - offset)
      {
        return false;
      }

      offset += section.bytes;
      m_sections.push_back(section);
    }

    return offset == fileBytes;
  }

  const CacheInfo& CacheFileReader::getInfo() const
  {
    return m_info;
  }

  size_t CacheFileReader::getSectionCount() const
  {
    return m_sections.size();
  }

  uint64_t CacheFileReader::getSectionBytes(const size_t section) const
  {
    return m_sections[section].bytes;
  }

  uint64_t CacheFileReader::getBytesRead() const
  {
    return m_bytesRead;
  }

  bool CacheFileReader::readSections(const size_t first,
                                     const size_t count,
                                     void* destination)
  {
    if (count == 0)
    {
      return true;
    }

    if (first >= m_sections.size() || count > m_sections.size() - first)
    {
      return false;
    }

    const std::span<const Section> sections = std::span(m_sections).subspan(first, count);
    const uint64_t bytes = sections.back().offset + sections.back().bytes - sections.front().offset;

    auto* const start = static_cast<unsigned char*>(destination);

    if (bytes > std::numeric_limits<size_t>::max() ||
        !m_file.readAt(sections.front().offset, { start, static_cast<size_t>(bytes) }))
    {
      return false;
    }

    m_bytesRead += bytes;

    return std::ranges::all_of(sections, [&](const Section& section) {
      return hashOf(start + (section.offset - sections.front().offset), static_cast<size_t>(section.bytes)) ==
             section.hash;
    });
  }

  TemporaryFile::TemporaryFile(const std::filesystem::path& target)
    : m_target(target),
      m_path(target)
  {
    m_path += uniqueSuffix();
    m_file = createNewFile(m_path);
    m_exists = m_file != nullptr;
  }

  TemporaryFile::~TemporaryFile()
  {
    m_file.reset();

    if (m_exists)
    {
      std::error_code ignored;
      std::filesystem::remove(m_path, ignored);
    }
  }

  std::FILE* TemporaryFile::getFile() const
  {
    return m_file.get();
  }

  bool TemporaryFile::finish()
  {
    if (!m_file)
    {
      return false;
    }

    const bool written = std::ferror(m_file.get()) == 0 && std::fflush(m_file.get()) == 0;

    return std::fclose(m_file.release()) == 0 && written;
  }

  bool TemporaryFile::commit()
  {
    if (!m_exists || m_file)
    {
      return false;
    }

    std::error_code error;
    std::filesystem::rename(m_path, m_target, error);

    m_exists = static_cast<bool>(error);

    return !error;
  }

  CacheWriteResult writeCacheFile(const std::filesystem::path& path,
                                  const CacheEntry& entry,
                                  const CancellationToken& cancellation)
  {
    TemporaryFile file(path);

    if (file.getFile() == nullptr)
    {
      return CacheWriteResult::failed;
    }

    if (!writeEntry(file.getFile(), entry, cancellation) || !file.finish())
    {
      return cancellation.isCancelled() ? CacheWriteResult::dropped : CacheWriteResult::failed;
    }

    return file.commit() ? CacheWriteResult::written : CacheWriteResult::dropped;
  }

} // namespace vke
