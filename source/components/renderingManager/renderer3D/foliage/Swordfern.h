#ifndef VKE_SWORDFERN_H
#define VKE_SWORDFERN_H

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <array>
#include <cstddef>
#include <cstdint>

namespace vke {

  // A procedural sword fern: fronds fanned around its base, each a leaf-textured strip that arches and sways. Submit it
  // with Renderer3D::renderSwordfern; it is rasterized or ray traced like the rest of the scene
  // (docs/architecture/foliage.md).
  struct Swordfern {
    glm::vec3 position = glm::vec3(0.0f);
    // Each frond is turned further around the base and starts a little lower than the one before
    int frondCount = 21;
    // A frond's length in world units; the leaf texture stretches over it
    int frondLength = 3;
    // The first frond's elevation at its base, in degrees
    float pitch = 77.5f;
    // How far a frond arches per unit of length, in radians; negative droops
    float bendStrength = -0.07f;
  };

  // The shape of a sword fern's geometry. Swordfern.glsl and Swordfern.comp generate it on the GPU; these are the counts
  // the draws and the traced buffers are sized with, mirrored there (headless test foliageLayout).
  namespace swordfern {

    // Strip rows per unit of frond length; SWORDFERN_ROWS_PER_LENGTH in Swordfern.glsl
    inline constexpr uint32_t rowsPerLength = 4;

    // The strip corners of one quad's two triangles; SWORDFERN_QUAD_CORNERS in Swordfern.comp, whose length is
    // SWORDFERN_VERTICES_PER_QUAD there
    inline constexpr std::array<uint32_t, 6> quadCorners { 0, 1, 2, 1, 3, 2 };

    // The vertex shader's push-constant block; mirrors SwordfernParams in Swordfern.glsl
    struct PushConstant {
      glm::mat4 model;
      int32_t frondLength;
      float pitch;
      float bendStrength;
      float time;
    };

    static_assert(offsetof(PushConstant, frondLength) == 64);
    static_assert(offsetof(PushConstant, pitch) == 68);
    static_assert(offsetof(PushConstant, bendStrength) == 72);
    static_assert(offsetof(PushConstant, time) == 76);
    static_assert(sizeof(PushConstant) == 80);

    // The velocity vertex shader's block (VelocitySwordfern.vert): the pose of the draw, then the foliage time of the
    // frame before, at which the same shape function gives each point's previous position
    struct VelocityPushConstant {
      PushConstant fern;
      float previousTime;
    };

    static_assert(offsetof(VelocityPushConstant, previousTime) == 80);
    static_assert(sizeof(VelocityPushConstant) == 84);

    // The generator's push-constant block in Swordfern.comp; the params start at 16, as their mat4 aligns them there
    struct GeneratorPushConstant {
      uint64_t vertices;
      uint32_t firstVertex;
      uint32_t vertexCount;
      PushConstant fern;
    };

    static_assert(offsetof(GeneratorPushConstant, firstVertex) == 8);
    static_assert(offsetof(GeneratorPushConstant, vertexCount) == 12);
    static_assert(offsetof(GeneratorPushConstant, fern) == 16);
    static_assert(sizeof(GeneratorPushConstant) == 96);

    [[nodiscard]] constexpr bool isEmpty(const Swordfern& fern)
    {
      return fern.frondCount <= 0 || fern.frondLength <= 0;
    }

    // Vertices of one frond's rasterized triangle strip: a left and a right edge vertex per row
    [[nodiscard]] constexpr uint32_t stripVertexCount(const Swordfern& fern)
    {
      return isEmpty(fern) ? 0 : 2 * (rowsPerLength * static_cast<uint32_t>(fern.frondLength) + 1);
    }

    // Vertices of the fern's traced triangle list: every strip quad of every frond as two triangles
    [[nodiscard]] constexpr uint32_t tracedVertexCount(const Swordfern& fern)
    {
      if (isEmpty(fern))
      {
        return 0;
      }

      return static_cast<uint32_t>(fern.frondCount) * rowsPerLength * static_cast<uint32_t>(fern.frondLength) *
             static_cast<uint32_t>(quadCorners.size());
    }

  } // namespace swordfern

} // namespace vke

#endif //VKE_SWORDFERN_H
