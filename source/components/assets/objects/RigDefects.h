#ifndef VKE_RIGDEFECTS_H
#define VKE_RIGDEFECTS_H

#include <string>
#include <vector>

// What is wrong with how a mesh is bound to its joints. Free of the engine and the GPU, as RiggedModelFile.h is.

struct aiMesh;

namespace vke {

  struct RigSkin;
  struct SmoothingMesh;

  // Appends a line to warnings for each kind of defect that would show as torn, stretched or flattened geometry once
  // the joints move, with how much of the mesh has it:
  // - vertices of more joints than a SkinVertex holds
  // - vertices whose weights do not add up to 1, without the negative ones, which Assimp does not give
  // - places where the mesh is split, as along a texture seam, and its sides are weighted differently
  // - triangles with corners that share no joint
  // - joints with an inverse bind matrix that flattens the mesh
  // Vertices without any joint count as following the first one. Reads the mesh's faces of three corners only.
  void describeSkinDefects(const aiMesh& mesh,
                           std::vector<std::string>& warnings);

  // Appends a line to warnings when shells of a skin that is smoothed, pieces that share no point of the mesh made of
  // it, lie open edge along open edge as if they were one surface: smoothing bends each by itself, so they come apart.
  // Shells that are closed, farther apart than a tenth of an edge, that lie over each other there or follow other bones
  // are taken as meant to be separate.
  void describeSplitShells(const SmoothingMesh& mesh,
                           const RigSkin& skin,
                           std::vector<std::string>& warnings);

} // namespace vke

#endif //VKE_RIGDEFECTS_H
