#ifndef VKE_CACHEDIRECTORY_H
#define VKE_CACHEDIRECTORY_H

#include <filesystem>
#include <string>

namespace vke {

  // Where the derived data cache keeps its files. Engine independent: checked by the derivedDataCache headless test.

  // Where this application's cache goes unless told otherwise: a directory named after its executable, in the user's
  // one for data that can be made again. Empty when the environment names none.
  [[nodiscard]] std::filesystem::path defaultCacheDirectory();

  // A directory name for an executable's file name, always the same for the same one: itself when it is of ASCII
  // letters, digits, dots, dashes and underscores only and not long, else what it has of these with a hash of all of
  // it.
  [[nodiscard]] std::string cacheFolderName(const std::filesystem::path& executableName);

  // Creates what is missing of the directory's path, for no other user to look into where the system has such rights.
  // Returns whether it is there.
  [[nodiscard]] bool createCacheDirectory(const std::filesystem::path& directory);

} // namespace vke

#endif //VKE_CACHEDIRECTORY_H
