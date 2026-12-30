#ifndef VKE_REGULARFILE_H
#define VKE_REGULARFILE_H

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>

namespace vke {

  struct FileCloser {
    void operator()(std::FILE* file) const
    {
      std::fclose(file);
    }
  };

  using FileHandle = std::unique_ptr<std::FILE, FileCloser>;

  // A file to write that was not there before. Null when it was, or cannot be created. Unbuffered.
  [[nodiscard]] FileHandle createNewFile(const std::filesystem::path& path);

  // A file open for reading, and only ever one with data on a disk: a pipe or a device in its place would keep whoever
  // opens or reads it waiting. Engine independent: checked by the derivedDataCache headless test.
  class RegularFile {
  public:
    // Nothing when there is none or it is something else. Returns at once whatever the path names.
    [[nodiscard]] static std::optional<RegularFile> find(const std::filesystem::path& path);

    // When it was opened
    [[nodiscard]] uint64_t getSize() const;

    // Returns false unless all of the destination was filled
    [[nodiscard]] bool readAt(uint64_t offset,
                              std::span<unsigned char> destination);

  private:
    FileHandle m_file;
    uint64_t m_size;

    RegularFile(FileHandle file,
                uint64_t size);
  };

} // namespace vke

#endif //VKE_REGULARFILE_H
