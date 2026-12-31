#ifndef VKE_LIGHTTILES_H
#define VKE_LIGHTTILES_H

#include "components/renderingManager/ViewMask.h"
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace vke {

  // Which point and spot lights can reach each part of one view's screen. The lights with a range that could reach the
  // view are ordered by view depth, the points first and then the spots. Depth bins, one set per type, hold the first
  // and last ordered index of the lights reaching each, and a mask per screen tile holds a bit per ordered light. A
  // fragment walks the set bits of its tile's mask inside its bin's indices. Lights without a range reach everything
  // and are listed apart.
  //
  // One view's data is an array of 32-bit words, offsets counted from the view's first: the header below, the bins, the
  // order (the light's slot in its type's buffer), the rangeless slots (points, then spots), a record per ordered light
  // for the tile test, then the masks, which a compute pass writes. shaders/common/LightTiles.glsl mirrors all of it,
  // the tile test and the bin of a depth included (headless test lightTiles).

  inline constexpr uint32_t s_lightTileSize = 32;
  inline constexpr uint32_t s_lightDepthBins = 64;
  // The tiles each way in one workgroup of the compute pass
  inline constexpr uint32_t s_lightTileGroup = 8;

  // Word offsets in the header
  inline constexpr uint32_t s_lightTilesX = 0;
  inline constexpr uint32_t s_lightTilesY = 1;
  inline constexpr uint32_t s_lightTileWords = 2;
  inline constexpr uint32_t s_lightPointCount = 3;
  inline constexpr uint32_t s_lightSpotCount = 4;
  inline constexpr uint32_t s_lightRangelessPointCount = 5;
  inline constexpr uint32_t s_lightRangelessSpotCount = 6;
  inline constexpr uint32_t s_lightOrderOffset = 7;
  inline constexpr uint32_t s_lightRangelessOffset = 8;
  inline constexpr uint32_t s_lightRecordOffset = 9;
  inline constexpr uint32_t s_lightMaskOffset = 10;
  inline constexpr uint32_t s_lightViewWidth = 11;
  inline constexpr uint32_t s_lightViewHeight = 12;
  inline constexpr uint32_t s_lightDepthScale = 13;
  inline constexpr uint32_t s_lightDepthBias = 14;
  inline constexpr uint32_t s_lightDepthPlane = 16; // Four floats: the view depth of p is dot(plane, vec4(p, 1))
  inline constexpr uint32_t s_lightProjection = 20; // Four floats: [0][0], [1][1], [2][0] and [2][1]
  inline constexpr uint32_t s_lightBinOffset = 24; // The point bins start here, the spot bins after them
  inline constexpr uint32_t s_lightBinWords = 2; // The first and last ordered index
  inline constexpr uint32_t s_lightRecordWords = 8; // The tile rectangle, then the cone of the light seen from the eye
  inline constexpr uint32_t s_lightOrderStart = s_lightBinOffset + 2 * s_lightDepthBins * s_lightBinWords;

  // A bin nothing reaches: its first index is past its last
  inline constexpr uint32_t s_lightNoFirst = 0xffffffffu;

  // How far a cone test may come short and still keep a light, against rounding
  inline constexpr float s_lightConeSlack = 1e-6f;

  // The light tile debug views' push constant block (post/LightTileDebug.frag)
  struct LightTileDebugPush {
    uint32_t base;          // The view's first word
    uint32_t walked;        // 1 to show the lights a fragment walks rather than the tile's
    float fullScaleLights;  // The count the heat map is red at
    float depthScale;       // The projection's [2][2] and [3][2]
    float depthOffset;
  };

  static_assert(sizeof(LightTileDebugPush) == 20);

  inline constexpr float s_lightTileHeatLights = 32.0f;

  struct LightSphere {
    glm::vec3 position;
    float range; // 0 when the light has no range
    ViewMask viewMask {}; // The views the light lights
  };

  // A view's camera. The projection is the perspective one rasterized with, jitter included, looking along -z.
  struct LightTileCamera {
    glm::mat4 view;
    glm::mat4 projection;
    uint32_t width;
    uint32_t height;
    float nearPlane;
    float farPlane;
    ViewMask viewMask {}; // The view's own; its lists hold only the lights that light it
  };

  // The tiles a light's screen bound covers, both ends included, and the cone from the eye around its sphere. cosine is
  // below 0 when the eye is inside the sphere, which then reaches every direction.
  struct LightRecord {
    uint32_t minTiles; // x | y << 16
    uint32_t maxTiles;
    glm::vec3 direction;
    float cosine;
    float sine;
  };

  // The cone from the eye around a tile's rays
  struct LightTileCone {
    glm::vec3 axis;
    float cosine;
    float sine;
  };

  [[nodiscard]] constexpr uint32_t lightTileCount(const uint32_t pixels)
  {
    return (pixels + s_lightTileSize - 1) / s_lightTileSize;
  }

  [[nodiscard]] constexpr uint32_t lightMaskWords(const size_t orderedLights)
  {
    return static_cast<uint32_t>((orderedLights + 31) / 32);
  }

  // Logarithmic bins between the near and far planes. A depth before the first bin or past the last is in that bin.
  [[nodiscard]] inline uint32_t lightDepthBin(const float depth,
                                              const float scale,
                                              const float bias)
  {
    const float bin = std::floor(std::log(std::max(depth, 1e-30f)) * scale + bias);

    return static_cast<uint32_t>(std::clamp(bin, 0.0f, static_cast<float>(s_lightDepthBins - 1)));
  }

  namespace light_tiles {

    struct Range {
      double low = 0.0;
      double high = 0.0;
      bool empty = true;

      void add(const double value)
      {
        low = empty ? value : std::min(low, value);
        high = empty ? value : std::max(high, value);
        empty = false;
      }
    };

    // The range of x / d over the disk of center (x, d) and radius r cut to d >= nearPlane. Its ends are where lines
    // from the eye touch the disk, or where the near plane cuts it.
    [[nodiscard]] inline Range slopeRange(const double x,
                                          const double d,
                                          const double r,
                                          const double nearPlane)
    {
      Range range;
      const double distanceSquared = x * x + d * d;

      if (distanceSquared > r * r)
      {
        const double tangent = std::sqrt(distanceSquared - r * r);
        const double scale = tangent / distanceSquared;

        for (const double side : { -1.0, 1.0 })
        {
          const double px = scale * (x * tangent - side * d * r);
          const double pd = scale * (side * x * r + d * tangent);

          if (pd >= nearPlane)
          {
            range.add(px / pd);
          }
        }
      }

      if (const double toNear = nearPlane - d; std::abs(toNear) <= r)
      {
        const double half = std::sqrt(r * r - toNear * toNear);
        range.add((x - half) / nearPlane);
        range.add((x + half) / nearPlane);
      }

      return range;
    }

    // The pixels a slope range covers, a pixel wider on each side
    [[nodiscard]] inline Range pixelRange(const Range& slopes,
                                          const double scale,
                                          const double offset,
                                          const double pixels)
    {
      Range range;

      for (const double slope : { slopes.low, slopes.high })
      {
        range.add(((scale * slope - offset) * 0.5 + 0.5) * pixels);
      }

      range.low -= 1.0;
      range.high += 1.0;

      return range;
    }

    // The most the view matrix lengthens a world vector, or somewhat more: 1 for a rotation or a mirror. An upper bound
    // on the largest singular value of its upper 3x3, from the largest absolute row sum of its Gram matrix.
    [[nodiscard]] inline double viewStretch(const glm::mat4& view)
    {
      const glm::dmat3 linear(view);
      const glm::dmat3 gram = glm::transpose(linear) * linear;
      double largest = 0.0;

      for (int i = 0; i < 3; ++i)
      {
        largest = std::max(largest, std::abs(gram[i].x) + std::abs(gram[i].y) + std::abs(gram[i].z));
      }

      return std::sqrt(largest);
    }

    // A sphere that holds a light's sphere in view space: its center, depth and radius, the radius widened by what the
    // shader's float distance to the light can be off by
    struct ViewSphere {
      glm::dvec3 center;
      double radius;

      [[nodiscard]] double depth() const
      {
        return -center.z;
      }
    };

    [[nodiscard]] inline ViewSphere viewSphere(const LightSphere& light,
                                               const glm::mat4& view,
                                               const double stretch)
    {
      const glm::vec3 size = glm::abs(light.position);
      const double magnitude = stretch * std::max(std::max(size.x, size.y), size.z) + glm::length(glm::vec3(view[3]));
      const glm::dvec4 center = glm::dmat4(view) * glm::dvec4(light.position, 1.0);

      return { glm::dvec3(center), stretch * light.range * (1.0 + 1e-5) + 1e-6 * magnitude };
    }

    [[nodiscard]] inline uint32_t packTiles(const double x,
                                            const double y,
                                            const LightTileCamera& camera)
    {
      const auto tile = [](const double pixel, const uint32_t extent) {
        const double last = lightTileCount(extent) - 1;

        return static_cast<uint32_t>(std::clamp(std::floor(pixel / s_lightTileSize), 0.0, last));
      };

      return tile(x, camera.width) | tile(y, camera.height) << 16;
    }

    // False when the sphere cannot reach a point of the view
    [[nodiscard]] inline bool boundLight(const ViewSphere& sphere,
                                         const LightTileCamera& camera,
                                         LightRecord& record)
    {
      const double depth = sphere.depth();
      const double nearPlane = camera.nearPlane * (1.0 - 1e-4);

      if (depth + sphere.radius < nearPlane || depth - sphere.radius > camera.farPlane * (1.0 + 1e-4))
      {
        return false;
      }

      const Range slopesX = slopeRange(sphere.center.x, depth, sphere.radius, nearPlane);
      const Range slopesY = slopeRange(sphere.center.y, depth, sphere.radius, nearPlane);

      if (slopesX.empty || slopesY.empty)
      {
        return false;
      }

      const glm::mat4& p = camera.projection;
      const Range x = pixelRange(slopesX, p[0][0], p[2][0], camera.width);
      const Range y = pixelRange(slopesY, p[1][1], p[2][1], camera.height);

      if (x.high < 0.0 || x.low > camera.width || y.high < 0.0 || y.low > camera.height)
      {
        return false;
      }

      record.minTiles = packTiles(x.low, y.low, camera);
      record.maxTiles = packTiles(x.high, y.high, camera);

      return true;
    }

    inline void coneLight(const ViewSphere& sphere,
                          LightRecord& record)
    {
      const double distance = glm::length(sphere.center);

      if (distance <= sphere.radius)
      {
        record.direction = glm::vec3(0.0f);
        record.cosine = -1.0f;
        record.sine = 0.0f;
        return;
      }

      const double sine = sphere.radius / distance;
      record.direction = glm::vec3(sphere.center / distance);
      record.cosine = static_cast<float>(std::sqrt(1.0 - sine * sine));
      record.sine = static_cast<float>(sine);
    }

  } // namespace light_tiles

  // The camera with its depth planes moved out to hold every point from nearest to farthest away from the eye along a
  // ray through the view, which the fog shades: toward the corners the nearest lie before the near plane, and a scaling
  // view matrix changes depths. Tiles built for it miss no light of those points.
  [[nodiscard]] inline LightTileCamera coveringRayDistances(LightTileCamera camera,
                                                            const float nearest,
                                                            const float farthest)
  {
    const glm::mat4& p = camera.projection;
    const double x = (1.0 + std::abs(p[2][0])) / std::abs(p[0][0]);
    const double y = (1.0 + std::abs(p[2][1])) / std::abs(p[1][1]);
    const double cosine = 1.0 / std::sqrt(1.0 + x * x + y * y);
    const double shrink = 1.0 / light_tiles::viewStretch(glm::inverse(camera.view));
    const double stretch = light_tiles::viewStretch(camera.view);

    camera.nearPlane = std::min(camera.nearPlane, static_cast<float>(nearest * cosine * shrink));
    camera.farPlane = std::max(camera.farPlane, static_cast<float>(farthest * stretch));

    return camera;
  }

  [[nodiscard]] inline glm::vec3 lightTileRay(const glm::vec2 pixel,
                                              const glm::vec2 extent,
                                              const glm::vec4& projection)
  {
    const glm::vec2 ndc = pixel / extent * 2.0f - 1.0f;

    return glm::normalize(glm::vec3((ndc.x + projection.z) / projection.x, (ndc.y + projection.w) / projection.y,
                                    -1.0f));
  }

  // The cone around tile (x, y), cut to the view at the right and bottom, a pixel wider on each side as the lights'
  // rectangles are
  [[nodiscard]] inline LightTileCone lightTileCone(const uint32_t x,
                                                   const uint32_t y,
                                                   const glm::vec2 extent,
                                                   const glm::vec4& projection)
  {
    const glm::vec2 corner = glm::vec2(x, y) * static_cast<float>(s_lightTileSize);
    const glm::vec2 low = corner - 1.0f;
    const glm::vec2 high = glm::min(corner + static_cast<float>(s_lightTileSize), extent) + 1.0f;
    const std::array corners {
      lightTileRay(low, extent, projection),
      lightTileRay({ high.x, low.y }, extent, projection),
      lightTileRay({ low.x, high.y }, extent, projection),
      lightTileRay(high, extent, projection)
    };

    LightTileCone cone {};
    cone.axis = glm::normalize(corners[0] + corners[1] + corners[2] + corners[3]);
    cone.cosine = 1.0f;

    // The sine by the cross product, which stays accurate for the narrowest tiles
    for (const glm::vec3& corner : corners)
    {
      cone.cosine = std::min(cone.cosine, glm::dot(cone.axis, corner));
      cone.sine = std::max(cone.sine, glm::length(glm::cross(cone.axis, corner)));
    }

    return cone;
  }

  // Whether the light's bit is set for tile (x, y): the tile is in its rectangle, and its cone meets the tile's
  [[nodiscard]] inline bool lightTouchesTile(const LightRecord& light,
                                             const uint32_t x,
                                             const uint32_t y,
                                             const LightTileCone& tile)
  {
    if (x < (light.minTiles & 0xffffu) || y < (light.minTiles >> 16) || x > (light.maxTiles & 0xffffu) ||
        y > (light.maxTiles >> 16))
    {
      return false;
    }

    // A tile cone of a right angle or more (a very wide view) does not bound the tile: its rectangle alone decides
    return tile.cosine <= 0.0f ||
           glm::dot(light.direction, tile.axis) >=
             light.cosine * tile.cosine - light.sine * tile.sine - s_lightConeSlack;
  }

  [[nodiscard]] inline LightRecord readLightRecord(const std::span<const uint32_t> data,
                                                   const uint32_t ordered)
  {
    const size_t at = data[s_lightRecordOffset] + static_cast<size_t>(ordered) * s_lightRecordWords;
    const auto number = [data, at](const size_t word) { return std::bit_cast<float>(data[at + word]); };

    return { data[at], data[at + 1], { number(2), number(3), number(4) }, number(5), number(6) };
  }

  // What the compute pass does: writes the masks into one view's data, which is sized for them
  inline void fillLightMasks(const std::span<uint32_t> data)
  {
    const glm::vec2 extent(data[s_lightViewWidth], data[s_lightViewHeight]);
    glm::vec4 projection;

    for (int i = 0; i < 4; ++i)
    {
      projection[i] = std::bit_cast<float>(data[s_lightProjection + i]);
    }

    const uint32_t tilesX = data[s_lightTilesX];
    const uint32_t words = data[s_lightTileWords];
    const size_t masks = data[s_lightMaskOffset];
    std::vector<LightTileCone> cones;
    cones.reserve(static_cast<size_t>(tilesX) * data[s_lightTilesY]);

    for (uint32_t y = 0; y < data[s_lightTilesY]; ++y)
    {
      for (uint32_t x = 0; x < tilesX; ++x)
      {
        cones.push_back(lightTileCone(x, y, extent, projection));
      }
    }

    std::fill_n(data.begin() + static_cast<std::ptrdiff_t>(masks), cones.size() * words, 0u);

    for (uint32_t i = 0; i < data[s_lightPointCount] + data[s_lightSpotCount]; ++i)
    {
      const LightRecord light = readLightRecord(data, i);

      for (uint32_t y = light.minTiles >> 16; y <= light.maxTiles >> 16; ++y)
      {
        for (uint32_t x = light.minTiles & 0xffffu; x <= (light.maxTiles & 0xffffu); ++x)
        {
          const size_t tile = static_cast<size_t>(y) * tilesX + x;

          if (lightTouchesTile(light, x, y, cones[tile]))
          {
            data[masks + tile * words + i / 32] |= 1u << (i % 32);
          }
        }
      }
    }
  }

  // Calls visit with each ordered light a fragment in pixel (x, y) at this view depth walks: the point lights when spot
  // is false. data[s_lightOrderOffset + index] is that light's slot.
  template <typename Visit>
  void walkLightTile(const std::span<const uint32_t> data,
                     const glm::uvec2 pixel,
                     const float depth,
                     const bool spot,
                     Visit&& visit)
  {
    const uint32_t bin = lightDepthBin(depth, std::bit_cast<float>(data[s_lightDepthScale]),
                                       std::bit_cast<float>(data[s_lightDepthBias]));
    const size_t at = s_lightBinOffset + ((spot ? s_lightDepthBins : 0) + bin) * s_lightBinWords;
    const uint32_t first = data[at];
    const uint32_t last = data[at + 1];

    if (first > last)
    {
      return;
    }

    const size_t tile = pixel.y / s_lightTileSize * data[s_lightTilesX] + pixel.x / s_lightTileSize;
    const size_t mask = data[s_lightMaskOffset] + tile * data[s_lightTileWords];

    for (uint32_t word = first / 32; word <= last / 32; ++word)
    {
      uint32_t bits = data[mask + word];
      bits &= word == first / 32 ? ~0u << (first % 32) : ~0u;
      bits &= word == last / 32 ? ~0u >> (31 - last % 32) : ~0u;

      for (; bits != 0; bits &= bits - 1)
      {
        visit(word * 32 + static_cast<uint32_t>(std::countr_zero(bits)));
      }
    }
  }

  // One view's ordering, bins and records. Reused between views and frames, so a warm build allocates nothing.
  class LightTileList {
  public:
    // points and spots are indexed by the lights' slots in their buffers
    void build(const LightTileCamera& camera,
               const std::span<const LightSphere> points,
               const std::span<const LightSphere> spots)
    {
      m_camera = camera;
      m_stretch = light_tiles::viewStretch(camera.view);
      m_ordered.clear();
      m_rangeless.clear();
      m_bins.fill({ s_lightNoFirst, 0 });

      m_points = addType(points);
      m_rangelessPoints = static_cast<uint32_t>(m_rangeless.size());
      m_spots = addType(spots);

      sliceDepths();
      fillBins(0, 0, m_points);
      fillBins(s_lightDepthBins, m_points, m_spots);
    }

    // The ranged lights that could reach the view, the points and then the spots
    [[nodiscard]] size_t orderedCount() const
    {
      return m_ordered.size();
    }

    // The words before the masks, which the CPU writes
    [[nodiscard]] size_t inputWords() const
    {
      return s_lightOrderStart + m_ordered.size() * (1 + s_lightRecordWords) + m_rangeless.size();
    }

    [[nodiscard]] size_t maskWords() const
    {
      return static_cast<size_t>(lightTileCount(m_camera.width)) * lightTileCount(m_camera.height) *
             lightMaskWords(m_ordered.size());
    }

    // Writes the first inputWords() words of a view's data, in order, since data may be mapped memory
    void write(const std::span<uint32_t> data) const
    {
      writeHeader(data);

      size_t at = s_lightBinOffset;

      for (const auto& [first, last] : m_bins)
      {
        data[at++] = first;
        data[at++] = last;
      }

      for (const Ordered& light : m_ordered)
      {
        data[at++] = light.slot;
      }

      for (const uint32_t slot : m_rangeless)
      {
        data[at++] = slot;
      }

      for (const Ordered& light : m_ordered)
      {
        at = writeRecord(data, at, light.record);
      }
    }

  private:
    struct Ordered {
      float depth;
      float nearest; // The depths the light reaches
      float farthest;
      uint32_t slot;
      LightRecord record;
    };

    LightTileCamera m_camera {};
    double m_stretch = 1.0;
    float m_scale = 0.0f;
    float m_bias = 0.0f;
    uint32_t m_points = 0;
    uint32_t m_spots = 0;
    uint32_t m_rangelessPoints = 0;
    std::vector<Ordered> m_ordered;
    std::vector<uint32_t> m_rangeless;
    std::array<std::array<uint32_t, 2>, 2 * s_lightDepthBins> m_bins {};

    // Appends a type's lights, those with a range in depth order, and returns how many of those could reach the view
    uint32_t addType(const std::span<const LightSphere> lights)
    {
      const size_t first = m_ordered.size();

      for (uint32_t slot = 0; slot < lights.size(); ++slot)
      {
        if (!lights[slot].viewMask.includes(m_camera.viewMask))
        {
          continue;
        }

        if (!(lights[slot].range > 0.0f))
        {
          m_rangeless.push_back(slot);
          continue;
        }

        const light_tiles::ViewSphere sphere = light_tiles::viewSphere(lights[slot], m_camera.view, m_stretch);
        Ordered light {
          .depth = static_cast<float>(sphere.depth()),
          .nearest = static_cast<float>((sphere.depth() - sphere.radius) * (1.0 - 1e-5)),
          .farthest = static_cast<float>((sphere.depth() + sphere.radius) * (1.0 + 1e-5)),
          .slot = slot,
          .record = {}
        };

        if (light_tiles::boundLight(sphere, m_camera, light.record))
        {
          light_tiles::coneLight(sphere, light.record);
          m_ordered.push_back(light);
        }
      }

      std::sort(m_ordered.begin() + static_cast<std::ptrdiff_t>(first), m_ordered.end(),
                [](const Ordered& a, const Ordered& b) {
                  return a.depth < b.depth || (a.depth == b.depth && a.slot < b.slot);
                });

      return static_cast<uint32_t>(m_ordered.size() - first);
    }

    // The bins slice the depths the ordered lights reach, within the planes, logarithmically, so none is spent on
    // depths no light reaches
    void sliceDepths()
    {
      float nearest = m_camera.farPlane;
      float farthest = m_camera.nearPlane;

      for (const Ordered& light : m_ordered)
      {
        nearest = std::min(nearest, light.nearest);
        farthest = std::max(farthest, light.farthest);
      }

      nearest = std::clamp(nearest, m_camera.nearPlane, m_camera.farPlane);
      farthest = std::clamp(farthest, nearest * 1.01f, std::max(m_camera.farPlane, nearest * 1.01f));
      m_scale = static_cast<float>(s_lightDepthBins) / std::log(farthest / nearest);
      m_bias = -std::log(nearest) * m_scale;
    }

    void fillBins(const uint32_t firstBin,
                  const uint32_t firstLight,
                  const uint32_t count)
    {
      // The shader's logarithm is not exact, so a light within this of a bin is in it
      constexpr float slack = 0.001f;

      for (uint32_t i = firstLight; i < firstLight + count; ++i)
      {
        const uint32_t low = lightDepthBin(m_ordered[i].nearest, m_scale, m_bias - slack);
        const uint32_t high = lightDepthBin(m_ordered[i].farthest, m_scale, m_bias + slack);

        for (uint32_t bin = low; bin <= high; ++bin)
        {
          auto& [first, last] = m_bins[firstBin + bin];
          first = std::min(first, i);
          last = std::max(last, i);
        }
      }
    }

    void writeHeader(const std::span<uint32_t> data) const
    {
      std::array<uint32_t, s_lightBinOffset> header {};
      const auto orderedCount = static_cast<uint32_t>(m_ordered.size());
      const auto rangelessCount = static_cast<uint32_t>(m_rangeless.size());
      const auto set = [&header](const uint32_t word, const float value) {
        header[word] = std::bit_cast<uint32_t>(value);
      };

      header[s_lightTilesX] = lightTileCount(m_camera.width);
      header[s_lightTilesY] = lightTileCount(m_camera.height);
      header[s_lightTileWords] = lightMaskWords(orderedCount);
      header[s_lightPointCount] = m_points;
      header[s_lightSpotCount] = m_spots;
      header[s_lightRangelessPointCount] = m_rangelessPoints;
      header[s_lightRangelessSpotCount] = rangelessCount - m_rangelessPoints;
      header[s_lightOrderOffset] = s_lightOrderStart;
      header[s_lightRangelessOffset] = s_lightOrderStart + orderedCount;
      header[s_lightRecordOffset] = s_lightOrderStart + orderedCount + rangelessCount;
      header[s_lightMaskOffset] = static_cast<uint32_t>(inputWords());
      header[s_lightViewWidth] = m_camera.width;
      header[s_lightViewHeight] = m_camera.height;
      set(s_lightDepthScale, m_scale);
      set(s_lightDepthBias, m_bias);

      for (int i = 0; i < 4; ++i)
      {
        set(s_lightDepthPlane + i, -m_camera.view[i][2]);
      }

      const glm::mat4& p = m_camera.projection;
      set(s_lightProjection, p[0][0]);
      set(s_lightProjection + 1, p[1][1]);
      set(s_lightProjection + 2, p[2][0]);
      set(s_lightProjection + 3, p[2][1]);

      std::copy(header.begin(), header.end(), data.begin());
    }

    static size_t writeRecord(const std::span<uint32_t> data,
                              size_t at,
                              const LightRecord& record)
    {
      data[at++] = record.minTiles;
      data[at++] = record.maxTiles;

      for (const float value : { record.direction.x, record.direction.y, record.direction.z, record.cosine,
                                 record.sine, 0.0f })
      {
        data[at++] = std::bit_cast<uint32_t>(value);
      }

      return at;
    }
  };

} // namespace vke

#endif //VKE_LIGHTTILES_H
