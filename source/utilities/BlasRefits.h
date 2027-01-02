#ifndef VKE_BLASREFITS_H
#define VKE_BLASREFITS_H

#include <algorithm>
#include <cstddef>
#include <cstdint>

// When the acceleration structure of a mesh that changes shape is refitted to it and when built again, and where the
// builds of a frame have their scratch memory. Engine-independent: checked by the blasRefits headless test.
namespace vke {

  // Of one acceleration structure. A refit takes a fraction of a build's time but keeps the tree of the shape it was
  // built for, so rays get slower the further the mesh is from that.
  class BlasRefits {
  public:
    enum class Action : uint8_t {
      none,
      refit,
      build
    };

    static constexpr uint32_t s_maxRefits = 60;

    // So many of the structures that change in a frame may be built again in it. It gets each its turn within
    // s_maxRefits frames of being due, without all that started together being built in one frame.
    [[nodiscard]] static constexpr size_t rebuildsPerFrame(const size_t changing)
    {
      return std::max<size_t>(1, (changing + s_maxRefits - 1) / s_maxRefits);
    }

    // The mesh has another shape than the structure
    void changeShape()
    {
      m_outdated = true;
    }

    // The mesh has other triangles than the structure, which only a build gives it
    void changeTriangles()
    {
      m_outdated = true;
      m_built = false;
    }

    [[nodiscard]] bool isOutdated() const
    {
      return m_outdated;
    }

    // What to record before rays are traced, after which the structure has the mesh's shape. rebuilds is how many more
    // may be built again this frame; a first build, also of other triangles, is always made and does not count.
    [[nodiscard]] Action update(size_t& rebuilds)
    {
      if (!m_outdated)
      {
        return Action::none;
      }

      m_outdated = false;

      const bool again = m_built && m_refits >= s_maxRefits && rebuilds > 0;

      if (m_built && !again)
      {
        ++m_refits;

        return Action::refit;
      }

      rebuilds -= again ? 1 : 0;
      m_built = true;
      m_refits = 0;

      return Action::build;
    }

  private:
    bool m_outdated = true;
    bool m_built = false;
    // Since the last build
    uint32_t m_refits = 0;
  };

  // Gives builds that run at once their own parts of a scratch buffer, and starts over, as another batch that has to
  // wait for the one before, when it is full
  class ScratchBatches {
  public:
    // The most a device can ask for (minAccelerationStructureScratchOffsetAlignment)
    static constexpr size_t s_alignment = 256;

    // Builds that need more in all go in several batches
    static constexpr size_t s_batchBytes = 16 * 1024 * 1024;

    struct Place {
      size_t offset = 0;
      // The first of another batch than the last place's
      bool startsBatch = false;
    };

    [[nodiscard]] static constexpr size_t align(const size_t bytes)
    {
      return (bytes + s_alignment - 1) / s_alignment * s_alignment;
    }

    // The buffer for builds of total aligned bytes, of which the largest has to fit
    [[nodiscard]] static constexpr size_t capacityFor(const size_t total,
                                                      const size_t largest)
    {
      return std::max(std::min(total, s_batchBytes), largest);
    }

    explicit ScratchBatches(const size_t capacity)
      : m_capacity(capacity)
    {}

    [[nodiscard]] Place place(const size_t bytes)
    {
      const size_t aligned = align(bytes);
      const bool full = m_used > 0 && m_used + aligned > m_capacity;
      const size_t offset = full ? 0 : m_used;
      m_used = offset + aligned;

      return { .offset = offset, .startsBatch = full };
    }

  private:
    size_t m_capacity;
    size_t m_used = 0;
  };

} // namespace vke

#endif //VKE_BLASREFITS_H
