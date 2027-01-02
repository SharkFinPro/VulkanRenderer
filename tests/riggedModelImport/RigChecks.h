#ifndef VKE_TEST_RIGCHECKS_H
#define VKE_TEST_RIGCHECKS_H

#include "source/components/assets/objects/RiggedModelFile.h"
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// What the checks of both source files share

namespace rigTest {

  inline int g_checks = 0;
  inline int g_failures = 0;

  inline void check(const bool condition,
                    const std::string& name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  inline const glm::quat s_identity(1.0f, 0.0f, 0.0f, 0.0f);

  inline std::string assetPath(const std::string& name)
  {
    return std::string(VKE_TEST_MODELS) + "/" + name;
  }

  inline vke::RiggedModelFile readRig(const std::string& path)
  {
    return vke::readRiggedModelFile(path.c_str(), s_identity);
  }

  inline bool isNear(const glm::vec3 a,
                     const glm::vec3 b)
  {
    return glm::length(a - b) < 1e-4f;
  }

  // A point of a bone's space where the rest pose has it
  inline glm::vec3 pointInWorld(const vke::RiggedModelFile& file,
                                const uint32_t bone,
                                glm::vec3 point)
  {
    for (auto at = static_cast<int32_t>(bone); at >= 0; at = file.bones[static_cast<size_t>(at)].parent)
    {
      const vke::BoneTransform& rest = file.bones[static_cast<size_t>(at)].rest;
      point = rest.rotation * (point * rest.scale) + rest.translation;
    }

    return point;
  }

  inline bool hasBones(const vke::RiggedModelFile& file,
                       const std::vector<std::string>& names,
                       const std::vector<int32_t>& parents)
  {
    if (file.bones.size() != names.size())
    {
      return false;
    }

    for (size_t i = 0; i < names.size(); ++i)
    {
      if (file.bones[i].name != names[i] || file.bones[i].parent != parents[i])
      {
        return false;
      }
    }

    return true;
  }

  inline std::filesystem::path writeText(const std::filesystem::path& directory,
                                         const std::string& name,
                                         const std::string& text)
  {
    const auto path = directory / name;
    std::ofstream file(path, std::ios::binary);
    file << text;

    if (!file)
    {
      throw std::runtime_error("cannot write fixture " + path.string());
    }

    return path;
  }

  template <typename Exception, typename Call>
  bool throwsError(const Call& call,
                   const std::string& part)
  {
    try
    {
      call();
    }
    catch (const Exception& e)
    {
      std::cout << "  (threw: " << e.what() << ")\n";
      return std::string(e.what()).find(part) != std::string::npos;
    }

    return false;
  }

  // The checks of the files written to the directory
  void checkFixtureFiles(const std::filesystem::path& directory);
  void checkDefects(const std::filesystem::path& directory);
  void checkClips(const std::filesystem::path& directory);
  void checkPoses();
  void checkBlends();
  void checkRests();
  void checkShapes(const std::filesystem::path& directory);
  void checkSkins();
  void checkSkinLevels();
  void checkSkinShader();
  void checkSmoothing();
  void checkShells();
  void checkSmoothingShader();
  // After checkFixtureFiles, as it reads some of its files
  void checkSkinFiles(const std::filesystem::path& directory);

} // namespace rigTest

#endif //VKE_TEST_RIGCHECKS_H
