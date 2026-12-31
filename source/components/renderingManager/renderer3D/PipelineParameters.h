#ifndef VKE_PIPELINEPARAMETERS_H
#define VKE_PIPELINEPARAMETERS_H

#include "components/pipelines/implementations/common/PipelineTypes.h"
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace vke {

  // A curtain folded into waves and lit with a noise-perturbed normal
  struct BumpyCurtainParameters {
    // Depth of the folds, per unit of height below the curtain's top (y = 5)
    float amplitude = 0.1f;
    // Folds per unit of x
    float period = 1.0f;
    float shininess = 10.0f;
    // How far the noise tilts the normal
    float noiseAmplitude = 0.5f;
    float noiseFrequency = 1.0f;

    [[nodiscard]] bool operator==(const BumpyCurtainParameters&) const = default;
  };

  // The model drawn as three dimensional crosses at points spread over its triangles
  struct CrossesParameters {
    static constexpr int s_maxLevel = 3;

    // The crosses snap to a grid of this many cells per model unit; not 0
    float quantize = 50.0f;
    // Half the length of a cross arm, in model units
    float size = 0.01f;
    float shininess = 10.0f;
    // The view depths chroma depth colors blue and red
    float blueDepth = 4.4f;
    float redDepth = 1.0f;
    // Each triangle edge is split into 2^level parts, up to the 13 crosses the shader can emit per triangle, which
    // cuts levels above 1 short. Clamped to 0 through s_maxLevel, since the shader's loop grows as 4^level
    int level = 1;
    // Colors the crosses by view depth
    bool useChromaDepth = false;

    [[nodiscard]] bool operator==(const CrossesParameters&) const = default;
  };

  // A mirror and glass surface over the room cube map
  struct CubeMapParameters {
    // 0 shows the refraction, 1 the reflection
    float mix = 0.0f;
    // The ratio of indices of refraction
    float refractionIndex = 1.4f;
    // White blended into the refraction
    float whiteMix = 0.2f;
    // How far the noise tilts the normal
    float noiseAmplitude = 0.0f;
    float noiseFrequency = 0.1f;

    [[nodiscard]] bool operator==(const CubeMapParameters&) const = default;
  };

  // A curtain folded into waves
  struct CurtainParameters {
    // Depth of the folds, per unit of height below the curtain's top (y = 5)
    float amplitude = 0.1f;
    // Folds per unit of x
    float period = 1.0f;
    float shininess = 10.0f;

    [[nodiscard]] bool operator==(const CurtainParameters&) const = default;
  };

  // A lit surface patterned with ellipses over its texture coordinates
  struct EllipticalDotsParameters {
    float shininess = 10.0f;
    // The ellipses' axes, in texture coordinates
    float sDiameter = 0.025f;
    float tDiameter = 0.025f;
    // Width of the soft edge between ellipse and surface
    float blendFactor = 0.0f;

    [[nodiscard]] bool operator==(const EllipticalDotsParameters&) const = default;
  };

  // The texture seen through a round lens that magnifies, twists and pixelates it
  struct MagnifyWhirlMosaicParameters {
    // The lens center and radius, in texture coordinates
    float lensS = 0.5f;
    float lensT = 0.5f;
    float lensRadius = 0.25f;
    float magnification = 1.0f;
    // Twist in radians per texture coordinate unit from the center
    float whirl = 0.0f;
    // Size of a mosaic tile, in texture coordinates
    float mosaic = 0.001f;

    [[nodiscard]] bool operator==(const MagnifyWhirlMosaicParameters&) const = default;
  };

  // Elliptical dots with edges roughened by noise
  struct NoisyEllipticalDotsParameters {
    float shininess = 10.0f;
    // The ellipses' axes, in texture coordinates
    float sDiameter = 0.025f;
    float tDiameter = 0.025f;
    // Width of the soft edge between ellipse and surface
    float blendFactor = 0.0f;
    // How far the noise moves an ellipse's edge
    float noiseAmplitude = 0.5f;
    float noiseFrequency = 1.0f;

    [[nodiscard]] bool operator==(const NoisyEllipticalDotsParameters&) const = default;
  };

  // A body that bends and swells
  struct SnakeParameters {
    // Signed strength of the bend; also shifts the swelling along the body
    float wiggle = 0.0f;

    [[nodiscard]] bool operator==(const SnakeParameters&) const = default;
  };

  // What one object submission draws with; std::monostate means the pipeline's defaults
  using PipelineParameters = std::variant<
    std::monostate,
    BumpyCurtainParameters,
    CrossesParameters,
    CubeMapParameters,
    CurtainParameters,
    EllipticalDotsParameters,
    MagnifyWhirlMosaicParameters,
    NoisyEllipticalDotsParameters,
    SnakeParameters
  >;

  // The pipeline's default parameters, or std::monostate for a pipeline without any
  [[nodiscard]] inline PipelineParameters defaultPipelineParameters(const PipelineType pipelineType)
  {
    switch (pipelineType)
    {
      case PipelineType::bumpyCurtain: return BumpyCurtainParameters{};
      case PipelineType::crosses: return CrossesParameters{};
      case PipelineType::cubeMap: return CubeMapParameters{};
      case PipelineType::curtain: return CurtainParameters{};
      case PipelineType::ellipticalDots: return EllipticalDotsParameters{};
      case PipelineType::magnifyWhirlMosaic: return MagnifyWhirlMosaicParameters{};
      case PipelineType::noisyEllipticalDots: return NoisyEllipticalDotsParameters{};
      case PipelineType::snake: return SnakeParameters{};
      default: return std::monostate{};
    }
  }

  // The parameters a submission draws with. Throws std::invalid_argument for another pipeline's parameters.
  [[nodiscard]] inline PipelineParameters resolvePipelineParameters(const PipelineType pipelineType,
                                                                    const PipelineParameters& parameters)
  {
    const PipelineParameters defaults = defaultPipelineParameters(pipelineType);

    if (std::holds_alternative<std::monostate>(parameters))
    {
      return defaults;
    }

    if (parameters.index() != defaults.index())
    {
      throw std::invalid_argument("The parameters given for the " + std::string(pipelineTypeName(pipelineType)) +
                                  " pipeline belong to another pipeline");
    }

    return parameters;
  }

  // A frame's distinct resolved parameters. Entry 0 is always std::monostate, so that the pipelines without parameters
  // are never split into several runs.
  class PipelineParameterList {
  public:
    // How many of the last entries add compares with, which keeps a frame of all different values linear
    static constexpr std::size_t s_lookBack = 16;

    // The index of an equal entry among the last ones, or of a new one
    [[nodiscard]] uint32_t add(const PipelineParameters& parameters)
    {
      if (std::holds_alternative<std::monostate>(parameters))
      {
        return 0;
      }

      const std::size_t size = m_entries.size();
      const std::size_t first = size > s_lookBack ? size - s_lookBack : 0;

      for (std::size_t i = size; i > first; --i)
      {
        if (m_entries[i - 1] == parameters)
        {
          return static_cast<uint32_t>(i - 1);
        }
      }

      m_entries.push_back(parameters);

      return static_cast<uint32_t>(size);
    }

    [[nodiscard]] const PipelineParameters& operator[](const uint32_t index) const
    {
      return m_entries[index];
    }

    [[nodiscard]] std::size_t size() const
    {
      return m_entries.size();
    }

    [[nodiscard]] std::size_t capacity() const
    {
      return m_entries.capacity();
    }

    // Forgets the entries from index size on, which is at least 1
    void truncate(const std::size_t size)
    {
      m_entries.resize(size);
    }

    // Keeps the storage, so a steady frame allocates nothing
    void clear()
    {
      truncate(1);
    }

  private:
    std::vector<PipelineParameters> m_entries = std::vector<PipelineParameters>(1);
  };

} // namespace vke

#endif //VKE_PIPELINEPARAMETERS_H
