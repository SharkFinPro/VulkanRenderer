#ifndef VKE_RIGSMOOTHING_H
#define VKE_RIGSMOOTHING_H

#include "RiggedModelFile.h"
#include "components/pipelines/implementations/vertexInputs/Vertex.h"
#include <glm/vec3.hpp>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

// Smoothing for posed meshes. A pass would move every point to the mean of its neighbors, which spreads a joint's bend
// over the surface but flattens its shape too, so what the passes take from the mesh at rest would be put back after
// them. As each pass is a sum, all of them are worked out here for the mesh at rest, and a pose needs none: a smoothed
// vertex is a sum over its joints, as one that is not smoothed (Le and Lewis, Direct Delta Mush Skinning and Variants,
// 2019). No device, so it can be checked headless.

namespace vke {

  // How far smoothing spreads a bend, in the mesh's units, for a figure of human size in meters
  constexpr float s_smoothingReach = 0.05f;

  // The most passes smoothing takes. A mesh twice as fine needs four times as many, so a very fine one is smoothed over
  // less than the reach rather than take any time to load.
  constexpr uint32_t s_maxSmoothingPasses = 256;

  // A mesh by its points: the vertices at one position, but for rounding, that follow the same joints alike are one, so
  // that it does not come apart where they are split, as along a texture seam, and lips that touch at rest still open.
  // Triangles with two corners at one point, or one that is not finite, are left out.
  struct SmoothingMesh {
    // The point of every vertex
    std::vector<uint32_t> points;
    // The first vertex of every point
    std::vector<uint32_t> vertices;
    // Point i has the neighbors from firstNeighbors[i] to firstNeighbors[i + 1], each once and in ascending order
    std::vector<uint32_t> firstNeighbors;
    std::vector<uint32_t> neighbors;
  };

  // What one joint gives a smoothed point: its matrix times the position, which is already times the weight, and so
  // takes the weight as its w. Laid out as a shader reads it.
  struct SmoothedPart {
    glm::vec3 position { 0.0f };
    uint16_t joint = 0;
    // Of s_skinWeightOne, which a point's parts add up to
    uint16_t weight = 0;
  };

  static_assert(sizeof(SmoothedPart) == 16);

  struct SmoothedPoint {
    // What the passes take from the point at rest, to be turned with its joints
    glm::vec3 offset { 0.0f };
    // Its parts go on to where the next point's begin
    uint32_t firstPart = 0;
  };

  static_assert(sizeof(SmoothedPoint) == 16);

  // A joint that smoothing gives a point less than this share of is left out, as the many far ones are
  constexpr float s_leastSmoothedShare = 1.0f / 1024.0f;

  // Of a vertex that is not smoothed
  constexpr uint32_t s_notSmoothed = 0xFFFFFFFF;

  struct SmoothedSkin {
    // For each vertex its smoothed point, or s_notSmoothed where nothing but its own one joint is near
    std::vector<uint32_t> vertices;
    // With one more at the end, for where the last one's parts end
    std::vector<SmoothedPoint> points;
    std::vector<SmoothedPart> parts;
  };

  // Throws std::invalid_argument unless there is a SkinVertex for each vertex and three indices for each triangle, all
  // of a vertex
  [[nodiscard]] SmoothingMesh makeSmoothingMesh(std::span<const Vertex> vertices,
                                                std::span<const SkinVertex> skin,
                                                std::span<const uint32_t> indices);

  // How far one pass spreads a bend: the root mean square of the distances between neighbors; 0 without any. Throws
  // std::invalid_argument unless there are as many vertices as the mesh was made of.
  [[nodiscard]] float measureSmoothingStep(const SmoothingMesh& mesh,
                                           std::span<const Vertex> vertices);

  // The passes of that step that spread a bend over the reach, which grows with the square root of their count: the even
  // count nearest to the square of reach / step. Even, as an odd one leaves a point nothing of itself. At most
  // s_maxSmoothingPasses, and 0, for no smoothing, when one pass already goes past the reach or either is 0. Throws
  // std::invalid_argument when either is negative or not finite.
  [[nodiscard]] uint32_t countSmoothingPasses(float step,
                                              float reach);

  // Makes each joint's box hold what the joint moves of smoothed points too, some of which are of other joints' vertices
  void growJointBounds(std::span<const SmoothedPart> parts,
                       std::span<SkinJoint> joints);

  // How far outside skinnedBounds, of joints with grown boxes, a smoothed vertex may be: what is put back is an offset
  // of at most largestOffset and the shape keys, each of at most its own of shapeLengths times its weight. There is a
  // transform for each joint's bone and a weight for each length.
  [[nodiscard]] float measureSmoothingMargin(std::span<const SkinJoint> joints,
                                             std::span<const BoneTransform> modelSpace,
                                             float largestOffset,
                                             std::span<const float> shapeLengths,
                                             std::span<const float> shapeWeights);

  // As RigSkin::smoothingReach has it; without points where nothing is smoothed. Appends to warnings, unless null, what
  // describeSplitShells (RigDefects.h) says of a skin that is.
  [[nodiscard]] SmoothedSkin smoothSkin(const RigSkin& skin,
                                        std::vector<std::string>* warnings = nullptr);

  // The skin after as many passes, for the vertices that the mesh was made of, or it throws std::invalid_argument. Where
  // the joints do not move apart it gives what the skin does.
  [[nodiscard]] SmoothedSkin makeSmoothedSkin(const SmoothingMesh& mesh,
                                              std::span<const Vertex> vertices,
                                              std::span<const SkinVertex> skin,
                                              uint32_t passes);

} // namespace vke

#endif //VKE_RIGSMOOTHING_H
