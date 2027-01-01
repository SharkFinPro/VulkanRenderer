#include "RiggedModelFile.h"
#include "ModelImport.h"
#include "utilities/RequireArgument.h"
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <algorithm>

namespace vke {

  bool modelFileHasRig(const char* path)
  {
    requireArgument(path, "modelFileHasRig", "path");

    Assimp::Importer importer;
    const aiScene* scene = readModelScene(importer, path, 0);

    return scene->HasAnimations() ||
           std::any_of(scene->mMeshes, scene->mMeshes + scene->mNumMeshes, [](const aiMesh* mesh) {
             return mesh->HasBones();
           });
  }

} // namespace vke
