#include "CacheDirectory.h"
#include "utilities/Hash64.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <system_error>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace vke {

  namespace {

    constexpr size_t s_maxFolderName = 64;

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
#elif defined(__APPLE__)
      return environmentPath("HOME") / "Library" / "Caches";
#else
      const std::filesystem::path caches = environmentPath("XDG_CACHE_HOME");

      // The specification has a relative one ignored
      return caches.is_absolute() ? caches : environmentPath("HOME") / ".cache";
#endif
    }

    // Without what marks it as a program. Empty when the system does not tell.
    std::filesystem::path executableName()
    {
#ifdef _WIN32
      // Longer than any path the system gives
      std::wstring path(32768, L'\0');
      path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));

      return std::filesystem::path(path).stem();
#elif defined(__APPLE__)
      uint32_t size = 0;
      static_cast<void>(_NSGetExecutablePath(nullptr, &size));
      std::string path(size, '\0');

      return _NSGetExecutablePath(path.data(), &size) == 0 ? std::filesystem::path(path.c_str()).filename()
                                                           : std::filesystem::path();
#else
      // What the system appends once the file was replaced while it runs, as by an update
      constexpr std::string_view deleted = " (deleted)";
      std::error_code error;
      std::string name = std::filesystem::read_symlink("/proc/self/exe", error).filename().string();

      if (name.ends_with(deleted))
      {
        name.resize(name.size() - deleted.size());
      }

      return name;
#endif
    }

    bool isPlain(const char8_t c)
    {
      return (c >= u8'a' && c <= u8'z') || (c >= u8'A' && c <= u8'Z') || (c >= u8'0' && c <= u8'9') || c == u8'-' ||
             c == u8'_' || c == u8'.';
    }

#ifndef _WIN32
    // mode_t is only for these
    constexpr mode_t s_ownerOnly = 0700;

    bool makeDirectory(const std::filesystem::path& directory)
    {
      std::error_code error;

      // Another process may have made it in between
      return ::mkdir(directory.c_str(), s_ownerOnly) == 0 || std::filesystem::is_directory(directory, error);
    }
#endif

  } // namespace

  std::filesystem::path defaultCacheDirectory()
  {
    const std::filesystem::path caches = userCacheDirectory();

    return caches.is_absolute() ? caches / "VulkanEngine" / "DerivedData" / cacheFolderName(executableName())
                                : std::filesystem::path();
  }

  std::string cacheFolderName(const std::filesystem::path& executableName)
  {
    const std::u8string text = executableName.u8string();
    std::string name;

    for (const char8_t c : text)
    {
      if (isPlain(c) && name.size() < s_maxFolderName)
      {
        name.push_back(static_cast<char>(c));
      }
    }

    // A dot at either end hides a directory or names another one
    if (!name.empty() && name.size() == text.size() && name.front() != '.' && name.back() != '.')
    {
      return name;
    }

    return "app-" + name + "-" + toHexadecimal(Hash64().update(text.data(), text.size()).digest());
  }

  bool createCacheDirectory(const std::filesystem::path& directory)
  {
    std::error_code error;

    if (std::filesystem::is_directory(directory, error))
    {
      return true;
    }

#ifdef _WIN32
    // The user's directory for caches is theirs alone already, and what is created in it has its rights
    std::filesystem::create_directories(directory, error);

    return std::filesystem::is_directory(directory, error);
#else
    const std::filesystem::path parent = directory.parent_path();

    return (parent.empty() || parent == directory || createCacheDirectory(parent)) && makeDirectory(directory);
#endif
  }

} // namespace vke
