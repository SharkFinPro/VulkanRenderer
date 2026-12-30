#ifndef VKE_MODEL_IO_SYSTEM_H
#define VKE_MODEL_IO_SYSTEM_H

#include <assimp/DefaultIOSystem.h>
#include <optional>
#include <string>
#include <string_view>

namespace vke {

  // The files of a glTF model, whose references to other files are URIs. A name is opened as written and, only when no
  // such file exists, percent-decoded, if that leads to a file in the model's folder. The model's own path is never
  // decoded. Only reads. All paths are UTF-8, as Assimp takes them.
  class ModelIOSystem final : public Assimp::IOSystem {
  public:
    explicit ModelIOSystem(std::string modelPath);

    [[nodiscard]] bool Exists(const char* name) const override;

    [[nodiscard]] char getOsSeparator() const override;

    Assimp::IOStream* Open(const char* name,
                           const char* mode = "rb") override;

    void Close(Assimp::IOStream* stream) override;

    [[nodiscard]] bool ComparePaths(const char* one,
                                    const char* second) const override;

  private:
    Assimp::DefaultIOSystem m_files;
    std::string m_modelPath;
    // The model path up to and including its last separator, which is what the importers put before a reference
    std::string m_folder;

    [[nodiscard]] std::string resolve(const char* name) const;

    [[nodiscard]] std::optional<std::string> decodedPath(std::string_view name) const;
  };

} // namespace vke

#endif //VKE_MODEL_IO_SYSTEM_H
