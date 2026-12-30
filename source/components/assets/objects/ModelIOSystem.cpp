#include "ModelIOSystem.h"
#include "ModelReference.h"
#include <assimp/IOStream.hpp>
#include <exception>
#include <filesystem>
#include <utility>

namespace {

  [[nodiscard]] std::filesystem::path fromUtf8(const std::string_view text)
  {
    return { std::u8string(text.begin(), text.end()) };
  }

  // Whether the path is a file that is in the folder once links are followed
  [[nodiscard]] bool isFileInFolder(const std::string& folder,
                                    const std::string& path)
  {
    try
    {
      const auto root = std::filesystem::weakly_canonical(fromUtf8(folder + "."));
      const auto file = std::filesystem::weakly_canonical(fromUtf8(path));
      const auto relative = file.lexically_relative(root);

      return std::filesystem::is_regular_file(file) && !relative.empty() && *relative.begin() != "..";
    }
    // A path that cannot be resolved, or a folder that is not UTF-8
    catch (const std::exception&)
    {
      return false;
    }
  }

} // namespace

namespace vke {

  ModelIOSystem::ModelIOSystem(std::string modelPath)
    : m_modelPath(std::move(modelPath)),
      // npos + 1 is 0: a path without a folder
      m_folder(m_modelPath.substr(0, m_modelPath.find_last_of("/\\") + 1))
  {}

  bool ModelIOSystem::Exists(const char* name) const
  {
    return m_files.Exists(resolve(name).c_str());
  }

  char ModelIOSystem::getOsSeparator() const
  {
    return m_files.getOsSeparator();
  }

  Assimp::IOStream* ModelIOSystem::Open(const char* name,
                                        const char* mode)
  {
    if (std::string_view(mode).find_first_of("wa+") != std::string_view::npos)
    {
      return nullptr;
    }

    return m_files.Open(resolve(name).c_str(), mode);
  }

  void ModelIOSystem::Close(Assimp::IOStream* stream)
  {
    m_files.Close(stream);
  }

  bool ModelIOSystem::ComparePaths(const char* one,
                                   const char* second) const
  {
    return m_files.ComparePaths(one, second);
  }

  std::string ModelIOSystem::resolve(const char* name) const
  {
    if (m_files.Exists(name))
    {
      return name;
    }

    return decodedPath(name).value_or(name);
  }

  std::optional<std::string> ModelIOSystem::decodedPath(const std::string_view name) const
  {
    if (name == m_modelPath || !name.starts_with(m_folder))
    {
      return std::nullopt;
    }

    std::string_view reference = name.substr(m_folder.size());

    // The importers add a '/' to a folder that ends in a backslash
    if (m_folder.ends_with('\\') && reference.starts_with('/'))
    {
      reference.remove_prefix(1);
    }

    const auto decoded = decodeModelReference(reference);

    if (!decoded || !isFileInFolder(m_folder, m_folder + *decoded))
    {
      return std::nullopt;
    }

    return m_folder + *decoded;
  }

} // namespace vke
