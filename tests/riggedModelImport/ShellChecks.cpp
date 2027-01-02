// The checks of which shells of a smoothed skin are warned of, as smoothing cannot join them (RigDefects.h)
#include "RigChecks.h"
#include "source/components/assets/objects/RigDefects.h"
#include "source/components/assets/objects/RiggedModelFile.h"
#include "source/components/assets/objects/RigSmoothing.h"
#include <glm/ext/vector_uint2.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

  using namespace rigTest;

  using Warnings = std::vector<std::string>;

  constexpr uint16_t s_half = vke::s_skinWeightOne / 2;

  // Half of joint 0 and half of joint 1, but for rounding
  constexpr vke::SkinVertex s_blended { .joints = { 0, 1, 0, 0 }, .weights = { s_half + 1, s_half, 0, 0 } };

  constexpr vke::SkinVertex follow(const uint16_t joint)
  {
    return { .joints = { joint, joint, joint, joint }, .weights = { vke::s_skinWeightOne, 0, 0, 0 } };
  }

  // Joint 3 is bone 0 again, bound in another way
  struct Shells {
    vke::ModelGeometry geometry;
    std::vector<vke::SkinVertex> vertices;

    [[nodiscard]] vke::RigSkin skin(const float reach) const
    {
      return {
        .geometry = std::make_shared<const vke::ModelGeometry>(geometry),
        .vertices = vertices,
        .joints = { { .bone = 0 }, { .bone = 1 }, { .bone = 2 }, { .bone = 0 } },
        .smoothingReach = reach
      };
    }
  };

  // A flat piece of x by y squares from the corner on
  void addSheet(Shells& shells,
                const glm::vec3 corner,
                const glm::uvec2 cells,
                const glm::vec2 cell,
                const vke::SkinVertex& skin)
  {
    const auto first = static_cast<uint32_t>(shells.vertices.size());
    const uint32_t side = cells.x + 1;

    for (uint32_t i = 0; i < side * (cells.y + 1); ++i)
    {
      const glm::vec2 at = cell * glm::vec2(i % side, i / side);
      shells.geometry.vertices.push_back({ .pos = corner + glm::vec3(at, 0.0f) });
      shells.vertices.push_back(skin);
    }

    for (uint32_t y = 0; y < cells.y; ++y)
    {
      for (uint32_t x = 0; x < cells.x; ++x)
      {
        const uint32_t i = first + y * side + x;
        shells.geometry.indices.insert(shells.geometry.indices.end(),
                                       { i, i + 1, i + side + 1, i, i + side + 1, i + side });
      }
    }
  }

  // A closed box of unit sides
  void addBox(Shells& shells,
              const glm::vec3 corner)
  {
    const auto first = static_cast<uint32_t>(shells.vertices.size());

    for (uint32_t i = 0; i < 8; ++i)
    {
      shells.geometry.vertices.push_back({ .pos = corner + glm::vec3(i & 1u, i >> 1 & 1u, i >> 2) });
      shells.vertices.push_back(s_blended);
    }

    for (const std::array<uint32_t, 4>& face : std::to_array<std::array<uint32_t, 4>>({
      { 0, 2, 3, 1 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 4, 6, 2 }, { 1, 3, 7, 5 }
    }))
    {
      for (const size_t corners : { 0, 1, 2, 0, 2, 3 })
      {
        shells.geometry.indices.push_back(first + face[corners]);
      }
    }
  }

  // Two sheets of 4 by 4 unit squares, the second to the right of the first, a gap away and as much higher as asked for
  Shells makePair(const float gap,
                  const vke::SkinVertex& right = s_blended,
                  const float up = 0.0f)
  {
    Shells shells;
    addSheet(shells, { 0.0f, 0.0f, 0.0f }, { 4, 4 }, { 1.0f, 1.0f }, s_blended);
    addSheet(shells, { 4.0f + gap, up, 0.0f }, { 4, 4 }, { 1.0f, 1.0f }, right);

    return shells;
  }

  Warnings describe(const Shells& shells)
  {
    const vke::RigSkin skin = shells.skin(0.0f);
    Warnings warnings;
    vke::describeSplitShells(vke::makeSmoothingMesh(skin.geometry->vertices, skin.vertices, skin.geometry->indices),
                             skin, warnings);

    return warnings;
  }

  Warnings split(const int edges)
  {
    return { "the skin: " + std::to_string(edges) + " open edges lie along another shell's but share no points with "
             "them, so smoothing does not join the shells and they come apart as the joints move" };
  }

  void checkSplit()
  {
    check(describe(makePair(0.05f)) == split(8), "shells a little apart: warned, with the edges of both");
    check(describe(makePair(-0.05f)) == split(8), "shells that overlap a little: warned");

    Shells turned = makePair(0.05f);

    for (vke::Vertex& vertex : turned.geometry.vertices)
    {
      vertex.pos = { vertex.pos.z, vertex.pos.y, vertex.pos.x };
    }

    check(describe(turned) == split(8), "shells along another axis: warned");

    constexpr vke::SkinVertex other { .joints = { 0, 1, 0, 0 }, .weights = { s_half + 2, s_half - 1, 0, 0 } };
    check(describe(makePair(0.0f, other)) == split(8), "shells in touch with other weights: warned");
    check(describe(makePair(0.0f, follow(3))) == split(8), "shells in touch, one bound in another way: warned");

    // The second sheet folded down at the seam
    Shells folded = makePair(0.0f, other);

    for (size_t i = 25; i < 50; ++i)
    {
      glm::vec3& position = folded.geometry.vertices[i].pos;
      position = { 4.05f, position.y, 4.0f - position.x };
    }

    check(describe(folded) == split(8), "shells at a right angle: warned");

    Shells twoSided = makePair(0.05f);
    const std::vector<uint32_t> front = twoSided.geometry.indices;
    twoSided.geometry.indices.insert(twoSided.geometry.indices.end(), front.rbegin(), front.rend());
    check(describe(twoSided) == split(8), "shells with triangles for both sides: warned");
  }

  void checkFineness()
  {
    Shells shells;
    addSheet(shells, { 0.0f, 0.0f, 0.0f }, { 4, 4 }, { 1.0f, 1.0f }, s_blended);
    addSheet(shells, { 4.02f, 0.0f, 0.0f }, { 8, 8 }, { 0.5f, 0.5f }, s_blended);
    check(describe(shells) == split(12), "a shell along one twice as fine: warned, with the edges of both");

    // Along the widest axis, so that the long edge has to be found from its middle
    Shells uneven;
    addSheet(uneven, { 0.0f, 0.0f, 0.0f }, { 64, 2 }, { 1.0f, 1.0f }, s_blended);
    addSheet(uneven, { 0.0f, 2.05f, 0.0f }, { 1, 1 }, { 64.0f, 1.0f }, s_blended);
    check(describe(uneven) == split(65), "a shell along one long edge: warned, with the edges of both");
  }

  void checkMeantToBeSeparate()
  {
    check(describe(makePair(0.0f)).empty(), "shells in touch: joined, so no warning");
    check(describe(makePair(0.5f)).empty(), "shells half an edge apart: no warning");
    check(describe(makePair(0.0f, follow(2))).empty(), "shells in touch of other bones: no warning");
    check(describe(makePair(0.05f, s_blended, 4.0f)).empty(), "shells that meet at a corner: no warning");

    Shells lined;
    addSheet(lined, { 0.0f, 0.0f, 0.0f }, { 4, 4 }, { 1.0f, 1.0f }, s_blended);
    addSheet(lined, { 0.0f, 0.0f, 0.05f }, { 4, 4 }, { 1.0f, 1.0f }, s_blended);
    check(describe(lined).empty(), "a lining under cloth: no warning");

    Shells boxes;
    addBox(boxes, { 0.0f, 0.0f, 0.0f });
    addBox(boxes, { 1.05f, 0.0f, 0.0f });
    check(describe(boxes).empty(), "closed shells a little apart: no warning");

    // A button on cloth
    Shells button;
    addSheet(button, { 0.0f, 0.0f, 0.0f }, { 8, 8 }, { 1.0f, 1.0f }, s_blended);
    addSheet(button, { 3.0f, 3.0f, 0.05f }, { 2, 2 }, { 1.0f, 1.0f }, s_blended);
    check(describe(button).empty(), "an open shell on the middle of another: no warning");

    Shells slit;
    addSheet(slit, { 0.0f, 0.0f, 0.0f }, { 4, 4 }, { 1.0f, 1.0f }, s_blended);
    addSheet(slit, { 0.0f, 4.05f, 0.0f }, { 4, 4 }, { 1.0f, 1.0f }, s_blended);
    check(describe(slit) == split(8), "two sheets around a slit: warned");
    // Joined at their left
    addSheet(slit, { -1.0f, 3.0f, 0.0f }, { 1, 1 }, { 1.0f, 1.0f }, s_blended);
    addSheet(slit, { -1.0f, 4.05f, 0.0f }, { 1, 1 }, { 1.0f, 1.0f }, s_blended);
    slit.geometry.indices.insert(slit.geometry.indices.end(), { 52, 53, 54 });
    check(describe(slit).empty(), "the lips of one shell: no warning");

    check(describe({}).empty(), "no triangles: no warning");
  }

  // Only a skin that is smoothed has the defect
  void checkSmoothSkin()
  {
    const Shells shells = makePair(0.05f);

    for (const auto& [reach, expected] : std::to_array<std::pair<float, Warnings>>({
      { 0.0f, {} }, { 0.1f, {} }, { 4.0f, split(8) }
    }))
    {
      Warnings warnings;
      (void)vke::smoothSkin(shells.skin(reach), &warnings);
      check(warnings == expected, "a skin smoothed over " + std::to_string(reach) + ": warned if it is at all");
    }
  }

} // namespace

namespace rigTest {

  void checkShells()
  {
    checkSplit();
    checkFineness();
    checkMeantToBeSeparate();
    checkSmoothSkin();
  }

} // namespace rigTest
