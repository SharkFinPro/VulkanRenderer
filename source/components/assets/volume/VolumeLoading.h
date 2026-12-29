#ifndef VKE_VOLUMELOADING_H
#define VKE_VOLUMELOADING_H

#include "VolumeScheduler.h"
#include "components/renderingManager/ViewMask.h"
#include "utilities/Bounds.h"
#include "utilities/Frustum.h"
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <span>
#include <utility>
#include <vector>

// The order in which a volume surface's first build is extracted and meshed, and the time the frame spends on meshes.
// Free of Vulkan and threads so both can be tested alone.
namespace vke {

  // A view as the ordering sees it
  struct VolumeView {
    ViewMask mask;
    glm::mat4 viewProjection { 1.0f };
    glm::vec3 position { 0.0f };
  };

  // One submission of a surface
  struct VolumePlacement {
    glm::mat4 model { 1.0f };
    ViewMask mask;
  };

  // One view of one placement, in the surface's local space
  struct ChunkViewpoint {
    glm::vec3 eye { 0.0f };
    // The world length of a local unit along each axis
    glm::vec3 scale { 1.0f };
    Frustum frustum;
    // False when no view draws the surface, so nothing is visible to this one
    bool draws = true;
  };

  // Bounds what a surface submitted very many times costs each frame
  inline constexpr size_t s_maxChunkViewpoints = 16;

  // Adds a viewpoint per placement and view, of the pairs whose masks draw the placement in the view or of the others
  inline void appendChunkViewpoints(const std::span<const VolumePlacement> placements,
                                    const std::span<const VolumeView> views,
                                    const bool draws,
                                    std::vector<ChunkViewpoint>& out)
  {
    for (const VolumePlacement& placement : placements)
    {
      const float determinant = glm::determinant(placement.model);

      if (!std::isfinite(determinant) || determinant == 0.0f)
      {
        continue;
      }

      const glm::mat4 toLocal = glm::inverse(placement.model);
      const glm::vec3 scale(glm::length(glm::vec3(placement.model[0])),
                            glm::length(glm::vec3(placement.model[1])),
                            glm::length(glm::vec3(placement.model[2])));

      for (const VolumeView& view : views)
      {
        if (placement.mask.includes(view.mask) != draws)
        {
          continue;
        }

        if (out.size() == s_maxChunkViewpoints)
        {
          return;
        }

        // The planes of viewProjection * model are the frustum in local space, mirrored or scaled alike
        out.push_back({ glm::vec3(toLocal * glm::vec4(view.position, 1.0f)), scale,
                        Frustum::fromViewProjection(view.viewProjection * placement.model), draws });
      }
    }
  }

  // Replaces out with a viewpoint per placement and view that draws it, or, when no view draws any, per placement and
  // view. A placement that flattens the surface has none.
  inline void makeChunkViewpoints(const std::span<const VolumePlacement> placements,
                                  const std::span<const VolumeView> views,
                                  std::vector<ChunkViewpoint>& out)
  {
    out.clear();

    appendChunkViewpoints(placements, views, true, out);

    if (out.empty())
    {
      appendChunkViewpoints(placements, views, false, out);
    }
  }

  // A chunk no view draws waits like one this many times as far away. It still matters to shadows and ray tracing, so
  // it is only ranked lower, never left out.
  inline constexpr float s_hiddenDistanceFactor = 2.0f;

  // What a chunk is ordered by, lowest first: the squared world distance from the nearest view to its bounds, scaled up
  // where the view does not see it. Without viewpoints it is unplacedKey, which leaves the chunks in the order they were
  // given.
  [[nodiscard]] inline float chunkLoadKey(const AABB& bounds,
                                          const std::span<const ChunkViewpoint> viewpoints,
                                          const float unplacedKey = 0.0f)
  {
    if (viewpoints.empty())
    {
      return unplacedKey;
    }

    float key = std::numeric_limits<float>::max();

    for (const ChunkViewpoint& viewpoint : viewpoints)
    {
      const glm::vec3 offset = (glm::clamp(viewpoint.eye, bounds.min, bounds.max) - viewpoint.eye) * viewpoint.scale;
      const float distance = glm::dot(offset, offset);
      const bool visible = viewpoint.draws && viewpoint.frustum.intersects(bounds);

      key = std::min(key, visible ? distance : distance * s_hiddenDistanceFactor * s_hiddenDistanceFactor);
    }

    return key;
  }

  // The job pool priority of a first-build job: below the default of 0 that edits run at, nearer chunks higher, so
  // surfaces sharing the pool are served nearest first too.
  [[nodiscard]] inline int chunkLoadPriority(const float key)
  {
    const float bucket = 4.0f * std::log2(1.0f + std::max(key, 0.0f));

    return -1 - static_cast<int>(std::min(bucket, 1000.0f));
  }

  // The share of the chunks whose boundsOf(chunk) come within radius of point that isPending(chunk); 0 when none do
  template <typename BoundsOf, typename IsPending>
  [[nodiscard]] float pendingShareNear(const uint32_t chunkCount,
                                       const glm::vec3 point,
                                       const float radius,
                                       BoundsOf&& boundsOf,
                                       IsPending&& isPending)
  {
    uint32_t near = 0;
    uint32_t pending = 0;

    for (uint32_t chunk = 0; chunk < chunkCount; ++chunk)
    {
      if (intersectsSphere(boundsOf(chunk), point, radius))
      {
        ++near;
        pending += isPending(chunk) ? 1 : 0;
      }
    }

    return near == 0 ? 0.0f : static_cast<float>(pending) / static_cast<float>(near);
  }

  // The first build's jobs that no worker has been given. Only a few are in the pool or waiting for their mesh at a
  // time, so a moving camera changes what comes next and the finished meshes held in memory are bounded. Frame thread
  // only.
  class VolumeJobQueue {
  public:
    void add(std::shared_ptr<ChunkJob> job)
    {
      m_waiting.push_back(std::move(job));
    }

    // Calls submit(job, key) for the jobs with the lowest keyOf(job) until window are outstanding, and drops the jobs
    // an edit took over.
    template <typename KeyOf, typename Submit>
    void submitNearest(const size_t window,
                       KeyOf&& keyOf,
                       Submit&& submit)
    {
      if (m_outstanding >= window || m_waiting.empty())
      {
        return;
      }

      rank(keyOf);

      const size_t count = std::min(window - m_outstanding, m_ranked.size());
      const auto end = m_ranked.begin() + static_cast<std::ptrdiff_t>(count);

      std::nth_element(m_ranked.begin(), end, m_ranked.end());
      std::sort(m_ranked.begin(), end);

      for (auto it = m_ranked.begin(); it != end; ++it)
      {
        std::shared_ptr<ChunkJob>& job = m_waiting[it->second];

        job->inWindow = true;
        ++m_outstanding;

        submit(job, it->first);

        job.reset();
      }

      std::erase(m_waiting, nullptr);
    }

    // A job's result was taken: it no longer counts against the window
    void delivered(ChunkJob& job)
    {
      if (job.inWindow)
      {
        job.inWindow = false;
        --m_outstanding;
      }
    }

    [[nodiscard]] size_t waitingCount() const
    {
      return m_waiting.size();
    }

    [[nodiscard]] size_t outstandingCount() const
    {
      return m_outstanding;
    }

    void clear()
    {
      m_waiting.clear();
      m_outstanding = 0;
    }

  private:
    std::vector<std::shared_ptr<ChunkJob>> m_waiting;

    // Key and index into m_waiting; scratch reused by every call
    std::vector<std::pair<float, size_t>> m_ranked;

    size_t m_outstanding = 0;

    template <typename KeyOf>
    void rank(KeyOf& keyOf)
    {
      std::erase_if(m_waiting, [](const std::shared_ptr<ChunkJob>& job) {
        return !job->firstBuild;
      });

      m_ranked.clear();

      for (size_t i = 0; i < m_waiting.size(); ++i)
      {
        m_ranked.emplace_back(keyOf(*m_waiting[i]), i);
      }
    }
  };

  // Edits' meshes built every frame whatever they cost, so no machine or budget makes an edit slower to show than a
  // fixed count of this many would
  inline constexpr uint32_t s_minimumEditMeshes = 16;

  // Spends a time budget a frame on creating meshes, for all surfaces together: beyond the edits' minimum, and one mesh
  // of the first build so that edits never stop it, a mesh predicted to overrun what is left waits for the next frame.
  // The first frame that creates any creates only those, and the second has half the budget: the driver's first uploads
  // and acceleration structure builds cost those frames milliseconds of their own, on top of what is budgeted.
  class VolumeMeshPacer {
  public:
    enum class Kind : uint8_t {
      edit,
      firstBuild
    };

    void beginFrame(const double budgetSeconds)
    {
      if (m_warmupFrames < 2 && m_built != std::array<uint32_t, 2> {})
      {
        ++m_warmupFrames;
      }

      m_budgetSeconds = budgetSeconds * 0.5 * m_warmupFrames;
      m_spentSeconds = 0.0;
      m_built = {};
    }

    [[nodiscard]] bool hasBuilt(const Kind kind) const
    {
      return m_built[static_cast<size_t>(kind)] > 0;
    }

    [[nodiscard]] bool allows(const Kind kind,
                              const size_t bytes) const
    {
      const uint32_t guaranteed = kind == Kind::edit ? s_minimumEditMeshes : 1;

      return m_built[static_cast<size_t>(kind)] < guaranteed ||
             (m_warmupFrames > 0 && m_spentSeconds + m_secondsPerByte * cost(bytes) <= m_budgetSeconds);
    }

    // Runs create, timing it by now(), a clock in seconds. One that throws counts against the frame too, as it may have
    // waited for memory first: with none to be had, the meshes that fail are spread over frames as others are.
    template <typename Now, typename Create>
    void build(const Kind kind,
               const size_t bytes,
               Now&& now,
               Create&& create)
    {
      const double start = now();

      try
      {
        create();
      }
      catch (...)
      {
        charge(kind, now() - start);
        throw;
      }

      const double seconds = charge(kind, now() - start);
      const double rate = seconds / cost(bytes);

      // A running average, so one slow allocation doesn't stall the frames after it
      m_secondsPerByte = m_secondsPerByte == 0.0 ? rate : m_secondsPerByte + (rate - m_secondsPerByte) * 0.1;
    }

    [[nodiscard]] double spentSeconds() const
    {
      return m_spentSeconds;
    }

  private:
    // What a mesh costs beyond its bytes (buffers, acceleration structure, upload request), as bytes
    static constexpr size_t s_fixedCostBytes = 32 * 1024;

    double m_budgetSeconds = 0.0;
    double m_spentSeconds = 0.0;
    double m_secondsPerByte = 0.0;
    std::array<uint32_t, 2> m_built {};

    // The earlier frames that have created meshes, up to 2
    uint32_t m_warmupFrames = 0;

    // Counts a mesh against the frame and returns the seconds it took
    double charge(const Kind kind,
                  const double elapsedSeconds)
    {
      const double seconds = std::max(elapsedSeconds, 0.0);

      m_spentSeconds += seconds;
      ++m_built[static_cast<size_t>(kind)];

      return seconds;
    }

    [[nodiscard]] static double cost(const size_t bytes)
    {
      return static_cast<double>(bytes + s_fixedCostBytes);
    }
  };

} // namespace vke

#endif //VKE_VOLUMELOADING_H
