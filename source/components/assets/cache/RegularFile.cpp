#include "RegularFile.h"
#include <utility>
#include <sys/stat.h>
#include <sys/types.h>
#ifdef _WIN32
#include <io.h>
#include <share.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace vke {

  namespace {

    // By the native path, as a narrow one cannot name every file on Windows
    FileHandle openFile(const std::filesystem::path& path,
                        const bool create)
    {
#ifdef _WIN32
      FileHandle file(_wfsopen(path.c_str(), create ? L"wbx" : L"rb", _SH_DENYNO));
#else
      // Not blocking, or a pipe without a writer would be waited for here. It means nothing for a regular file.
      const int flags = create ? O_WRONLY | O_CREAT | O_EXCL : O_RDONLY | O_NONBLOCK | O_NOCTTY;
      const int descriptor = ::open(path.c_str(), flags | O_CLOEXEC, 0666);

      if (descriptor < 0)
      {
        return nullptr;
      }

      FileHandle file(::fdopen(descriptor, create ? "wb" : "rb"));

      if (!file)
      {
        ::close(descriptor);
      }
#endif

      if (file)
      {
        // What is read and written is in large pieces already, which a buffer would only split
        std::setvbuf(file.get(), nullptr, _IONBF, 0);
      }

      return file;
    }

    // Nothing unless it is a regular file. On Windows opening does not wait and no pipe or device has a path in a
    // directory, but a link could lead to one, which this tells as well.
    std::optional<uint64_t> regularSize(std::FILE* file)
    {
#ifdef _WIN32
      struct _stat64 status {};
      const bool regular = _fstat64(_fileno(file), &status) == 0 && (status.st_mode & _S_IFMT) == _S_IFREG;
#else
      struct stat status {};
      const bool regular = ::fstat(::fileno(file), &status) == 0 && S_ISREG(status.st_mode);
#endif

      return regular ? std::optional(static_cast<uint64_t>(status.st_size)) : std::nullopt;
    }

    bool seekTo(std::FILE* file,
                const uint64_t offset)
    {
#ifdef _WIN32
      return _fseeki64(file, static_cast<int64_t>(offset), SEEK_SET) == 0;
#else
      return ::fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
    }

  } // namespace

  FileHandle createNewFile(const std::filesystem::path& path)
  {
    return openFile(path, true);
  }

  RegularFile::RegularFile(FileHandle file,
                           const uint64_t size)
    : m_file(std::move(file)),
      m_size(size)
  {
  }

  std::optional<RegularFile> RegularFile::find(const std::filesystem::path& path)
  {
    FileHandle file = openFile(path, false);
    const std::optional<uint64_t> size = file ? regularSize(file.get()) : std::nullopt;

    return size ? std::optional(RegularFile(std::move(file), *size)) : std::nullopt;
  }

  uint64_t RegularFile::getSize() const
  {
    return m_size;
  }

  bool RegularFile::readAt(const uint64_t offset,
                           const std::span<unsigned char> destination)
  {
    return seekTo(m_file.get(), offset) &&
           std::fread(destination.data(), 1, destination.size(), m_file.get()) == destination.size();
  }

} // namespace vke
