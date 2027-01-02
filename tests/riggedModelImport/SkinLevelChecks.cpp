// Ordering a skinned mesh by its levels of detail. main.cpp describes the whole check.
#include "RigChecks.h"
#include "source/components/assets/objects/SkinLevels.h"
#include "source/components/assets/objects/RigPose.h"
#include "source/components/assets/objects/RigSkin.h"
#include "source/utilities/JobPool.h"
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace rigTest {

  namespace {

    // Six vertices, each with its own number in all that goes by vertex, and a level of the last triangle alone
    vke::RigSkin makeSkin()
    {
      vke::ModelGeometry geometry;
      vke::RigSkin skin;

      for (uint32_t i = 0; i < 6; ++i)
      {
        geometry.vertices.push_back({ .pos = { static_cast<float>(i), 0.0f, 0.0f } });

        vke::SkinVertex influences;
        influences.joints[0] = static_cast<uint16_t>(i);
        skin.vertices.push_back(influences);

        // Vertex i is moved by i % 3 shapes
        skin.shapes.firstDeltas.push_back(static_cast<uint32_t>(skin.shapes.deltas.size()));

        for (uint32_t shape = 0; shape < i % 3; ++shape)
        {
          skin.shapes.deltas.push_back({ .position = { static_cast<float>(i), 0.0f, 0.0f }, .shape = shape });
        }
      }

      skin.shapes.firstDeltas.push_back(static_cast<uint32_t>(skin.shapes.deltas.size()));
      geometry.indices = { 0, 1, 2, 2, 1, 3, 5, 3, 4 };
      skin.geometry = std::make_shared<const vke::ModelGeometry>(std::move(geometry));

      return skin;
    }

    bool hasShapesOf(const vke::SkinShapes& shapes,
                     const size_t vertex,
                     const uint32_t original)
    {
      const uint32_t first = shapes.firstDeltas[vertex];
      const uint32_t count = shapes.firstDeltas[vertex + 1] - first;
      bool same = count == original % 3;

      for (uint32_t i = 0; same && i < count; ++i)
      {
        const vke::ShapeDelta& delta = shapes.deltas[first + i];
        same = delta.shape == i && delta.position.x == static_cast<float>(original);
      }

      return same;
    }

    constexpr uint32_t s_sides = 24;
    constexpr uint32_t s_rings = 60;
    constexpr float s_length = 12.0f;

    // How far a shape key takes the limb's surface outward: a ring around the second bone
    float swellingAt(const float along)
    {
      return 0.3f * (1.0f - std::cos(glm::two_pi<float>() * glm::clamp((along - 2.0f) / 2.0f, 0.0f, 1.0f)));
    }

    // Between its rings the limb is straight
    float limbSwellingAt(const float along)
    {
      const float ring = (along / s_length + 0.5f) * static_cast<float>(s_rings);
      const auto placeOf = [](const float number) {
        return s_length * (number / static_cast<float>(s_rings) - 0.5f);
      };

      return glm::mix(swellingAt(placeOf(std::floor(ring))), swellingAt(placeOf(std::ceil(ring))), glm::fract(ring));
    }

    // A limb of two bones along x that bends at 0, where the second one's vertices begin: flat along its length at rest
    struct Limb {
      std::vector<vke::RigBone> bones;
      vke::RigSkin skin;
    };

    Limb makeLimb(const float smoothingReach)
    {
      Limb limb;
      limb.bones = { { .name = "upper", .parent = -1, .rest = {} }, { .name = "lower", .parent = 0, .rest = {} } };
      limb.skin.joints = { { .bone = 0 }, { .bone = 1 } };
      limb.skin.smoothingReach = smoothingReach;
      limb.skin.shapes.shapes = { { .name = "ring" } };
      vke::ModelGeometry geometry;

      for (uint32_t i = 0; i < (s_rings + 1) * s_sides; ++i)
      {
        const float along = s_length * (static_cast<float>(i / s_sides) / static_cast<float>(s_rings) - 0.5f);
        const float angle = glm::two_pi<float>() * static_cast<float>(i % s_sides) / static_cast<float>(s_sides);
        const glm::vec3 normal(0.0f, std::cos(angle), std::sin(angle));
        const std::array influences { vke::SkinInfluence { .joint = along > 0.01f ? 1u : 0u, .weight = 1.0f } };

        geometry.vertices.push_back({ .pos = glm::vec3(along, 0.0f, 0.0f) + normal, .normal = normal, .texCoord = {} });
        limb.skin.vertices.push_back(vke::packSkinVertex(influences));
        limb.skin.shapes.firstDeltas.push_back(i);
        limb.skin.shapes.deltas.push_back({ .position = swellingAt(along) * normal });
      }

      for (uint32_t i = 0; i < s_rings * s_sides; ++i)
      {
        const uint32_t beside = i % s_sides + 1 < s_sides ? i + 1 : i + 1 - s_sides;
        geometry.indices.insert(geometry.indices.end(),
                                { i, beside, i + s_sides, beside, beside + s_sides, i + s_sides });
      }

      limb.skin.shapes.firstDeltas.push_back(static_cast<uint32_t>(geometry.vertices.size()));
      limb.skin.geometry = std::make_shared<const vke::ModelGeometry>(std::move(geometry));

      return limb;
    }

    // How far the level's edges are, at most, from where the limb's own bones put them once it bends by a right
    // angle, or how far from its swelling
    float measureBend(const Limb& limb,
                      const vke::ModelLods& lods,
                      const vke::ModelLod& level)
    {
      const glm::quat turn = glm::angleAxis(glm::half_pi<float>(), glm::vec3(0.0f, 0.0f, 1.0f));
      const std::vector<vke::Vertex>& vertices = limb.skin.geometry->vertices;
      const float step = s_length / static_cast<float>(s_rings);
      const auto bend = [&](const glm::vec3 position) { return position.x > 0.01f ? turn * position : position; };
      float worst = 0.0f;

      for (uint32_t i = 0; i < level.indexCount; ++i)
      {
        const glm::vec3 a = vertices[lods.indices[level.firstIndex + i]].pos;
        const glm::vec3 b = vertices[lods.indices[level.firstIndex + i - i % 3 + (i + 1) % 3]].pos;

        for (const float share : { 0.25f, 0.5f, 0.75f })
        {
          const glm::vec3 place = glm::mix(a, b, share);

          // The limb itself has no bone for what is between the two rings at the joint
          if (std::abs(place.x - 0.5f * step) > step)
          {
            worst = std::max(worst, glm::length(glm::mix(bend(a), bend(b), share) - bend(place)));
            worst = std::max(worst, std::abs(glm::mix(limbSwellingAt(a.x), limbSwellingAt(b.x), share) -
                                             limbSwellingAt(place.x)));
          }
        }
      }

      return worst;
    }

    void checkBend(const float smoothingReach,
                   const size_t poseCount)
    {
      const Limb limb = makeLimb(smoothingReach);
      const vke::ModelGeometry& geometry = *limb.skin.geometry;
      const vke::SmoothedSkin smoothed = vke::smoothSkin(limb.skin);
      const vke::LodPoses poses = vke::makeSkinLodPoses(limb.bones, limb.skin, smoothed);
      const vke::ModelLods plain = vke::generateModelLods(geometry.vertices, geometry.indices, {});
      const vke::ModelLods bending = vke::generateModelLods(geometry.vertices, geometry.indices, {}, poses);

      check(poses.size() == poseCount, "skin levels: the poses");
      check(!plain.levels.empty() && measureBend(limb, plain, plain.levels.front()) > 4.0f * plain.levels.front().error,
            "skin levels: made for the rest alone they break where it bends or swells");
      check(!bending.levels.empty() && std::ranges::all_of(bending.levels, [&](const vke::ModelLod& level) {
              return measureBend(limb, bending, level) <= 2.0f * level.error;
            }), "skin levels: made for its poses they stray as far as their errors say");
    }

    // Smoothing spreads a bend over more rings and leaves the rest of the limb alone
    void checkSmoothedPoses()
    {
      const Limb limb = makeLimb(0.5f);
      const std::vector<vke::Vertex>& vertices = limb.skin.geometry->vertices;
      const vke::LodPoses poses = vke::makeSkinLodPoses(limb.bones, limb.skin, vke::smoothSkin(limb.skin));
      // About z, with no shape key on
      const std::vector<glm::vec3>& plain = poses[4];
      const std::vector<glm::vec3>& smooth = poses[5];
      float plainStep = 0.0f;
      float smoothStep = 0.0f;
      bool same = true;

      for (size_t i = 0; i + s_sides < vertices.size(); ++i)
      {
        plainStep = std::max(plainStep, glm::distance(plain[i], plain[i + s_sides]));
        smoothStep = std::max(smoothStep, glm::distance(smooth[i], smooth[i + s_sides]));
        same = same && (std::abs(vertices[i].pos.x) < 3.0f || glm::distance(plain[i], smooth[i]) < 1e-3f);
      }

      check(same && smoothStep < 0.6f * plainStep, "skin levels: the smoothed poses");
    }

    // Whether all that goes by vertex has the order of the geometry's, whose vertices say their number
    bool hasVerticesTogether(const vke::RigSkin& skin,
                             const std::vector<uint32_t>& smoothed)
    {
      bool together = skin.vertices.size() == 6 && skin.shapes.firstDeltas.size() == 7 && smoothed.size() == 6;

      for (size_t i = 0; together && i < skin.vertices.size(); ++i)
      {
        const auto number = static_cast<uint32_t>(skin.geometry->vertices[i].pos.x);
        together = skin.vertices[i].joints[0] == number && smoothed[i] == 10 + number &&
                   hasShapesOf(skin.shapes, i, number);
      }

      return together;
    }

    void checkOrder()
    {
      vke::RigSkin skin = makeSkin();
      std::vector<uint32_t> smoothed { 10, 11, 12, 13, 14, 15 };
      const std::vector<vke::Vertex> original = skin.geometry->vertices;
      const std::vector<uint32_t> triangles = skin.geometry->indices;
      const auto made = vke::orderSkinByLevels(skin, smoothed,
                                               { .indices = { 5, 3, 4 }, .levels = { { 0, 3, 0.5f } } });

      check(made.levels.size() == 2 && made.levels[0].vertexCount == 6 && made.levels[0].indexCount == 9 &&
            made.levels[1].vertexCount == 3 && made.levels[1].indexCount == 3, "skin levels: what each has");

      const auto coarse = vke::firstPackedIndex(made.levels, 1);
      check(std::all_of(made.indices.begin() + coarse, made.indices.begin() + coarse + 3,
                        [](const uint32_t index) { return index < 3; }),
            "skin levels: the coarser one needs the first vertices alone");

      const auto& geometry = *skin.geometry;
      const auto whole = vke::firstPackedIndex(made.levels, 0);
      bool same = geometry.indices.size() == triangles.size();

      for (size_t i = 0; same && i < triangles.size(); ++i)
      {
        same = geometry.vertices[geometry.indices[i]].pos == original[triangles[i]].pos &&
               made.indices[whole + i] == geometry.indices[i];
      }

      check(same, "skin levels: the skin has its triangles, in their order");
      check(hasVerticesTogether(skin, smoothed), "skin levels: a vertex keeps its joints, smoothing and shapes");
    }

    void checkWithoutLevels()
    {
      vke::RigSkin plain = makeSkin();
      const auto geometryBefore = plain.geometry;
      std::vector<uint32_t> unsmoothed;
      const auto none = vke::orderSkinByLevels(plain, unsmoothed, {});
      check(none.levels.size() == 1 && none.indices == plain.geometry->indices && plain.geometry == geometryBefore,
            "skin levels: without any, it stays as it is");
    }

  } // namespace

  void checkSkinLevels()
  {
    checkBend(0.0f, 3);
    checkBend(0.5f, 6);
    checkSmoothedPoses();
    checkOrder();
    checkWithoutLevels();
  }

} // namespace rigTest
