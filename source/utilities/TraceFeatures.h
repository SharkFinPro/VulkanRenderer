#ifndef VKE_TRACEFEATURES_H
#define VKE_TRACEFEATURES_H

#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <atomic>
#include <cstdint>

// What the choice of a ray traced view's path asks of a render object, one bit each, so that the renderer need not ask
// every object every frame (TracedSummary.h). No Vulkan, so it can be checked headless.

namespace vke {

  inline constexpr uint32_t s_traceRefractive = 1u;
  inline constexpr uint32_t s_traceTwoSided = 2u;
  inline constexpr uint32_t s_traceMirrored = 4u;
  inline constexpr uint32_t s_traceReflectivityRange = 8u; // outside [0, 1]
  inline constexpr uint32_t s_traceAlphaCutout = 16u;
  inline constexpr uint32_t s_traceReflective = 32u;

  // Whether the model matrix turns front faces into back faces
  [[nodiscard]] inline bool mirrorsFaces(const glm::mat4& model)
  {
    return glm::determinant(glm::mat3(model)) < 0.0f;
  }

  // A render object's feature bits. The object tells it each new value; NaN reflectivity is out of range.
  class TraceFeatures {
  public:
    // Goes up whenever the bits of any object change, and only then
    [[nodiscard]] static uint64_t getChanges() { return s_changes.load(std::memory_order_relaxed); }

    void setReflectivity(const float reflectivity)
    {
      const uint32_t range = !(reflectivity >= 0.0f && reflectivity <= 1.0f) ? s_traceReflectivityRange : 0u;
      const uint32_t reflective = !(reflectivity <= 0.0f) ? s_traceReflective : 0u;

      assign((m_features & ~(s_traceReflectivityRange | s_traceReflective)) | range | reflective);
    }

    void setRefractivity(const float refractivity) { setFeature(s_traceRefractive, refractivity > 0.0f); }

    void setTwoSided(const bool twoSided) { setFeature(s_traceTwoSided, twoSided); }

    void setAlphaCutoff(const float alphaCutoff) { setFeature(s_traceAlphaCutout, alphaCutoff > 0.0f); }

    void setModelMatrix(const glm::mat4& model) { setFeature(s_traceMirrored, mirrorsFaces(model)); }

    [[nodiscard]] uint32_t get() const { return m_features; }

  private:
    void setFeature(const uint32_t feature,
                    const bool has)
    {
      assign(has ? m_features | feature : m_features & ~feature);
    }

    void assign(const uint32_t features)
    {
      if (features != m_features)
      {
        m_features = features;
        s_changes.fetch_add(1, std::memory_order_relaxed);
      }
    }

    static inline std::atomic<uint64_t> s_changes { 0 };

    uint32_t m_features = 0;
  };

} // namespace vke

#endif //VKE_TRACEFEATURES_H
