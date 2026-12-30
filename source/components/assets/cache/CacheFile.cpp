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

#ifdef _WIN32
#include <share.h>
#endif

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

    // Between looks at the cancellation
    constexpr size_t s_writeBytes = 4 * 1024 * 1024;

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
      if (start.size() < headerBytes(0) || !std::equal(s_magic.begin(), s_magic.end(), start.begin()) ||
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

    // By the native path, as a narrow one cannot name every file on Windows
    FileHandle openFile(const std::filesystem::path& path,
                        const bool write)
    {
#ifdef _WIN32
      FileHandle file(_wfsopen(path.c_str(), write ? L"wb" : L"rb", _SH_DENYNO));
#else
      FileHandle file(std::fopen(path.c_str(), write ? "wb" : "rb"));
#endif

      if (file)
      {
        // What is read and written is in large pieces already, which a buffer would only split
        std::setvbuf(file.get(), nullptr, _IONBF, 0);
      }

      return file;
    }

    bool seek(std::FILE* file,
              const uint64_t offset,
              const int origin = SEEK_SET)
    {
#ifdef _WIN32
      return _fseeki64(file, static_cast<int64_t>(offset), origin) == 0;
#else
      return fseeko(file, static_cast<off_t>(offset), origin) == 0;
#endif
    }

    // 0 when it cannot be told
    uint64_t sizeOf(std::FILE* file)
    {
      if (!seek(file, 0, SEEK_END))
      {
        return 0;
      }

#ifdef _WIN32
      const int64_t size = _ftelli64(file);
#else
      const off_t size = ftello(file);
#endif

      return size > 0 ? static_cast<uint64_t>(size) : 0;
    }

    std::vector<unsigned char> makeHeader(const CacheEntry& entry)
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

      uint64_t offset = headerBytes(entry.sections.size());

      for (const std::span<const unsigned char> section : entry.sections)
      {
        appendNumber(header, offset);
        appendNumber(header, static_cast<uint64_t>(section.size()));
        appendNumber(header, hashOf(section.data(), section.size()));

        offset += section.size();
      }

      appendNumber(header, hashOf(header.data(), header.size()));

      return header;
    }

    bool writeAll(std::FILE* file,
                  const std::span<const unsigned char> bytes,
                  const CancellationToken& cancellation)
    {
      for (size_t at = 0; at < bytes.size(); at += s_writeBytes)
      {
        const size_t count = std::min(bytes.size() - at, s_writeBytes);

        if (cancellation.isCancelled() || std::fwrite(bytes.data() + at, 1, count, file) != count)
        {
          return false;
        }
      }

      return true;
    }

    bool writeEntry(std::FILE* file,
                    const CacheEntry& entry,
                    const CancellationToken& cancellation)
    {
      return writeAll(file, makeHeader(entry), cancellation) &&
             std::ranges::all_of(entry.sections, [&](const std::span<const unsigned char> section) {
               return writeAll(file, section, cancellation);
             });
    }

    // Another for each file, in this process and in others
    std::string uniqueSuffix()
    {
      std::random_device random;

      return "." + std::to_string(random()) + "-" + std::to_string(random()) + TemporaryFile::s_extension;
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

  std::optional<CacheFileReader> CacheFileReader::open(const std::filesystem::path& path,
                                                       const CacheKey& key)
  {
    std::optional<CacheFileReader> reader { CacheFileReader() };
    reader->m_file = openFile(path, false);

    if (!reader->m_file || !reader->readHeader(key))
    {
      reader.reset();
    }

    return reader;
  }

  bool CacheFileReader::readHeader(const CacheKey& key)
  {
    std::array<unsigned char, headerBytes(s_maxCacheSections)> header {};
    const uint64_t fileBytes = sizeOf(m_file.get());
    const auto available = static_cast<size_t>(std::min<uint64_t>(fileBytes, header.size()));

    if (!seek(m_file.get(), 0) || std::fread(header.data(), 1, available, m_file.get()) != available ||
        !isHeader(std::span(header).first(available)))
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

  bool CacheFileReader::read(const size_t first,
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

    if (bytes > std::numeric_limits<size_t>::max() || !seek(m_file.get(), sections.front().offset) ||
        std::fread(destination, 1, static_cast<size_t>(bytes), m_file.get()) != bytes)
    {
      return false;
    }

    m_bytesRead += bytes;

    const auto* read = static_cast<const unsigned char*>(destination);

    return std::ranges::all_of(sections, [&](const Section& section) {
      return hashOf(read + (section.offset - sections.front().offset), static_cast<size_t>(section.bytes)) ==
             section.hash;
    });
  }

  TemporaryFile::TemporaryFile(const std::filesystem::path& target)
    : m_target(target),
      m_path(target)
  {
    m_path += uniqueSuffix();
    m_file = openFile(m_path, true);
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
