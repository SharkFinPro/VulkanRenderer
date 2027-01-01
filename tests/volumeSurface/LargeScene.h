// volumeSurface --large: a surface of 4732 chunks filling in around a camera in its middle, with the times it took and
// the frame times while it did. Flags, all after --large: --ray-tracing, --cap FPS, --workers N, --budget MS, --upload
// MIB, --turn-at MS (turns the camera about), --edit-at MS (paints and carves for 60 frames), --edit-loaded CELLS (one
// edit of that radius once loaded, timed), --two (a second surface beside the first), --release-at MS, --exit-at MS
// (closes mid-load), --post N (frames measured once loaded), --hold (runs until closed).
#ifndef VKE_TESTS_LARGESCENE_H
#define VKE_TESTS_LARGESCENE_H

#include "../common/testConfig.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/volume/VolumeSource.h>
#include <source/components/assets/volume/VolumeSurface.h>
#include <source/components/lighting/LightingManager.h>
#include <source/components/lighting/lights/Light.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/VulkanEngine.h>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace large {

  constexpr float CELL_SIZE = 0.25f;
  constexpr int CHUNK_CELLS = 16;
  constexpr glm::ivec3 CHUNKS { 26, 7, 26 };
  constexpr uint32_t WARMUP = 60;

  using Clock = std::chrono::steady_clock;

  struct Options {
    bool rayTracing = false;
    bool two = false;
    bool hold = false;
    double cap = 0.0;
    double budget = -1.0;
    double upload = -1.0;
    double turnAt = -1.0;
    double editAt = -1.0;
    double editLoaded = -1.0;
    double releaseAt = -1.0;
    double exitAt = -1.0;
    double workers = 0.0;
    double post = 300.0;
  };

  [[nodiscard]] inline bool parseSwitch(const std::string& flag,
                                        Options& options)
  {
    const std::array<std::pair<const char*, bool*>, 3> switches { {
      { "--ray-tracing", &options.rayTracing }, { "--two", &options.two }, { "--hold", &options.hold }
    } };

    for (const auto& [name, target] : switches)
    {
      if (flag == name)
      {
        *target = true;
        return true;
      }
    }

    return false;
  }

  [[nodiscard]] inline double* numberFor(const std::string& flag,
                                         Options& options)
  {
    const std::array<std::pair<const char*, double*>, 10> numbers { {
      { "--cap", &options.cap }, { "--budget", &options.budget }, { "--upload", &options.upload },
      { "--turn-at", &options.turnAt }, { "--edit-at", &options.editAt }, { "--edit-loaded", &options.editLoaded },
      { "--release-at", &options.releaseAt }, { "--exit-at", &options.exitAt }, { "--workers", &options.workers },
      { "--post", &options.post }
    } };

    for (const auto& [name, target] : numbers)
    {
      if (flag == name)
      {
        return target;
      }
    }

    return nullptr;
  }

  [[nodiscard]] inline std::optional<Options> parse(const int argc,
                                                    char** argv)
  {
    Options options;

    for (int i = 2; i < argc; ++i)
    {
      const std::string flag = argv[i];

      if (parseSwitch(flag, options))
      {
        continue;
      }

      double* number = numberFor(flag, options);

      if (!number || i + 1 >= argc)
      {
        std::cerr << "Unknown flag or missing value: " << flag << std::endl;
        return std::nullopt;
      }

      *number = std::atof(argv[++i]);
    }

    return options;
  }

  struct Sphere {
    glm::vec3 center { 0.0f };
    float radius = 0.0f;
    bool add = true;
  };

  // Rolling ground under a grid of floating balls, computed on demand, with spheres the edits add and remove
  class Terrain final : public vke::VolumeSource {
  public:
    void fill(const vke::VolumeRegion& region,
              uint32_t,
              std::span<float> distance,
              std::span<uint8_t> material) const override
    {
      const std::shared_lock lock(m_mutex);
      const glm::ivec3 size = vke::extent(region);
      size_t out = 0;

      for (int z = region.min.z; z < region.min.z + size.z; ++z)
      {
        for (int y = region.min.y; y < region.min.y + size.y; ++y)
        {
          for (int x = region.min.x; x < region.min.x + size.x; ++x, ++out)
          {
            const glm::vec3 p(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z));

            distance[out] = sample(p);
            material[out] = static_cast<uint8_t>(p.y < 36.0f ? 1 : (p.y < 64.0f ? 2 : 3));
          }
        }
      }
    }

    [[nodiscard]] vke::VolumeRegion bounds() const override
    {
      return { { 0, 0, 0 }, CHUNKS * CHUNK_CELLS + 1 };
    }

    void edit(const Sphere& sphere,
              vke::VolumeSurface& surface)
    {
      const std::unique_lock lock(m_mutex);

      m_edits.push_back(sphere);
      surface.invalidate({ glm::ivec3(glm::floor(sphere.center - sphere.radius)) - 1,
                           glm::ivec3(glm::ceil(sphere.center + sphere.radius)) + 2 });
    }

  private:
    mutable std::shared_mutex m_mutex;
    std::vector<Sphere> m_edits;

    [[nodiscard]] float sample(const glm::vec3 p) const
    {
      const float height = 40.0f + 14.0f * std::sin(p.x * 0.045f) * std::cos(p.z * 0.04f) +
                           6.0f * std::sin(p.x * 0.13f + p.z * 0.09f);
      const glm::vec2 cell = glm::mod(glm::vec2(p.x, p.z), 32.0f) - 16.0f;
      const float ball = glm::length(glm::vec3(cell.x, p.y - 82.0f - 8.0f * std::sin(p.x * 0.02f), cell.y)) - 9.0f;
      float distance = std::min(p.y - height, ball);

      for (const Sphere& sphere : m_edits)
      {
        const float brush = glm::length(p - sphere.center) - sphere.radius;
        distance = sphere.add ? std::min(distance, brush) : std::max(distance, -brush);
      }

      return distance;
    }
  };

  struct Surface {
    std::shared_ptr<Terrain> source;
    std::shared_ptr<vke::VolumeSurface> surface;
    glm::mat4 model { 1.0f };
    // When each chunk was first drawn, in ms since the surfaces were created; below 0 for never
    std::vector<double> shownAt;
  };

  struct Sample {
    double frame = 0.0;
    double volume = 0.0;
    double gpu = 0.0;
    double uploads = 0.0;
    bool loading = false;
  };

  [[nodiscard]] inline size_t chunkOf(const vke::AABB& bounds)
  {
    const glm::ivec3 c(glm::round(bounds.min / (CELL_SIZE * CHUNK_CELLS)));

    return static_cast<size_t>(c.x + CHUNKS.x * (c.y + CHUNKS.y * c.z));
  }

  inline void observe(Surface& surface,
                      const double time)
  {
    for (const vke::DisplayedChunk& chunk : surface.surface->getDisplayedChunks())
    {
      double& at = surface.shownAt[chunkOf(chunk.localBounds)];

      if (at < 0.0)
      {
        at = time;
      }
    }
  }

  inline void printColumn(const std::string& name,
                          std::vector<double> values)
  {
    std::ranges::sort(values);

    if (values.empty())
    {
      return;
    }

    std::cout << "  " << std::left << std::setw(14) << name << " p50 " << std::setw(8) << values[values.size() / 2]
              << " p99 " << std::setw(8) << values[(values.size() - 1) * 99 / 100] << " max " << values.back() << '\n';
  }

  inline void printPhase(const std::vector<Sample>& samples,
                         const bool loading)
  {
    std::array<std::vector<double>, 4> columns;

    for (const Sample& sample : samples)
    {
      if (sample.loading == loading)
      {
        columns[0].push_back(sample.frame);
        columns[1].push_back(sample.volume);
        columns[2].push_back(sample.gpu);
        columns[3].push_back(sample.uploads);
      }
    }

    std::cout << (loading ? "while loading, " : "once loaded, ") << columns[0].size() << " frames (ms)\n";
    printColumn("frame", columns[0]);
    printColumn("volume cpu", columns[1]);
    printColumn("gpu", columns[2]);
    printColumn("gpu uploads", columns[3]);
  }

  // A distance band around the camera, in front of it or behind
  struct Ring {
    float inner = 0.0f;
    float outer = 0.0f;
    bool front = true;
  };

  // When the surface's chunks of the ring showed
  inline void collectRing(const Surface& surface,
                          const glm::vec3 eye,
                          const Ring& ring,
                          std::vector<double>& times)
  {
    constexpr float size = CELL_SIZE * CHUNK_CELLS;

    for (size_t chunk = 0; chunk < surface.shownAt.size(); ++chunk)
    {
      const auto index = static_cast<int>(chunk);
      const glm::ivec3 c(index % CHUNKS.x, (index / CHUNKS.x) % CHUNKS.y, index / (CHUNKS.x * CHUNKS.y));
      const glm::vec3 low = glm::vec3(surface.model[3]) + glm::vec3(c) * size;
      const float distance = glm::length(glm::clamp(eye, low, low + size) - eye);
      const bool ahead = low.z + 0.5f * size > eye.z;

      if (surface.shownAt[chunk] >= 0.0 && ahead == ring.front && distance >= ring.inner && distance < ring.outer)
      {
        times.push_back(surface.shownAt[chunk]);
      }
    }
  }

  inline void printRing(const std::vector<Surface>& surfaces,
                        const glm::vec3 eye,
                        const Ring& ring)
  {
    std::vector<double> times;

    for (const Surface& surface : surfaces)
    {
      collectRing(surface, eye, ring, times);
    }

    if (times.empty())
    {
      return;
    }

    std::ranges::sort(times);
    std::cout << (ring.front ? "  +z " : "  -z ") << "within " << std::setw(5) << ring.outer << " chunks "
              << std::setw(5) << times.size() << " half at " << std::setw(8) << times[times.size() / 2] << " all at "
              << times.back() << " ms\n";
  }

  // For rings around the camera, in front of it and behind, when half and all of each ring's chunks showed
  inline void printRings(const std::vector<Surface>& surfaces,
                         const glm::vec3 eye)
  {
    constexpr std::array<float, 6> limits { 0.0f, 8.0f, 16.0f, 28.0f, 44.0f, 1000.0f };

    for (const bool front : { true, false })
    {
      for (size_t i = 1; i < limits.size(); ++i)
      {
        printRing(surfaces, eye, { limits[i - 1], limits[i], front });
      }
    }
  }

  // The engine with the large scene's view and light, and what has been measured of it
  class Session {
  public:
    explicit Session(const Options& options)
      : m_options(options),
        m_renderer({
          .window { .width = 1280, .height = 720, .title = "Volume Surface", .closeOnEscape = true },
          .camera { .position = { 0.0f, 0.0f, 0.0f } },
          .imGui { .useDockspace = false, .detachableWindows = false },
          .rendering { .rayTracingEnabled = options.rayTracing, .presentMode = vke::PresentMode::mailbox },
          .jobs { .workerCount = static_cast<uint32_t>(options.workers) }
        })
    {
      const auto rendering = m_renderer.getRenderingManager();

      m_view = rendering->createView(testView({ .name = "Scene View", .presentation = vke::ViewPresentation::mainWindow }));
      m_view->setProjectionParameters(70.0f, 0.1f, 500.0f);
      rendering->setFrameRateLimit(options.cap);

      if (options.upload >= 0.0)
      {
        rendering->setUploadBytesPerFrame(static_cast<uint64_t>(options.upload * 1024.0 * 1024.0));
      }

      if (options.budget >= 0.0)
      {
        rendering->setVolumeMeshTimeBudget(options.budget);
      }

      m_light = m_renderer.getLightingManager()->createPointLight({ 52.0f, 45.0f, 52.0f }, { 1.0f, 0.95f, 0.9f },
                                                                  0.052f, 0.83f, 0.24f);
    }

    void run()
    {
      while (m_renderer.isActive() && !finished())
      {
        const Clock::time_point start = Clock::now();

        if (m_frameIndex == WARMUP)
        {
          m_created = start;
          createSurfaces();
        }

        const bool measuring = m_frameIndex >= WARMUP;

        if (measuring && !script(millisecondsSinceCreated(start)))
        {
          break;
        }

        renderFrame();

        if (measuring)
        {
          measure(start);
        }
      }

      print();
    }

  private:
    Options m_options;
    vke::VulkanEngine m_renderer;
    std::shared_ptr<vke::View> m_view;
    std::shared_ptr<vke::Light> m_light;
    std::vector<Surface> m_surfaces;
    std::vector<Sample> m_samples;
    glm::vec3 m_eye { 48.0f, 21.0f, 48.0f };
    Clock::time_point m_created;
    Clock::time_point m_editStart;
    uint64_t m_frameIndex = 0;
    uint64_t m_loadedFrame = 0;
    double m_loadedAt = -1.0;
    double m_nearAt = -1.0;
    uint32_t m_after = 0;
    uint32_t m_editFrames = 0;
    uint32_t m_timedEditFrames = 0;
    bool m_timedEdit = false;
    bool m_timedEditShown = false;
    bool m_turned = false;
    bool m_released = false;

    [[nodiscard]] double millisecondsSinceCreated(const Clock::time_point time) const
    {
      return std::chrono::duration<double, std::milli>(time - m_created).count();
    }

    [[nodiscard]] bool finished() const
    {
      if (m_released)
      {
        return m_after > 120;
      }

      return m_loadedAt >= 0.0 && !m_options.hold && m_after > static_cast<uint32_t>(m_options.post);
    }

    void createSurfaces()
    {
      for (int i = 0; i < (m_options.two ? 2 : 1); ++i)
      {
        Surface surface;
        surface.source = std::make_shared<Terrain>();
        surface.surface = m_renderer.getAssetManager()->createVolumeSurface(
          { .cellSize = CELL_SIZE, .chunkCells = CHUNK_CELLS }, surface.source);
        surface.model = glm::translate(glm::mat4(1.0f), glm::vec3(static_cast<float>(i) * 104.0f, 0.0f, 0.0f));
        surface.shownAt.assign(static_cast<size_t>(CHUNKS.x) * CHUNKS.y * CHUNKS.z, -1.0);
        m_surfaces.push_back(std::move(surface));
      }
    }

    [[nodiscard]] static bool due(const double at,
                                  const double time)
    {
      return at >= 0.0 && time >= at;
    }

    // What the flags ask for at this time; false to close the engine now
    [[nodiscard]] bool script(const double time)
    {
      if (!m_turned && due(m_options.turnAt, time))
      {
        m_turned = true;
        std::cout << "turned at " << time << " ms, frame " << m_frameIndex - WARMUP << std::endl;
      }

      if (due(m_options.editAt, time))
      {
        editDuringLoad();
      }

      if (!m_released && due(m_options.releaseAt, time))
      {
        releaseSurfaces();
      }

      if (due(m_options.exitAt, time))
      {
        std::cout << "closing mid-load" << std::endl;
        return false;
      }

      timeEdit();

      return true;
    }

    // Alternately builds and carves near the camera, where chunks show first, and far from it, where they show last
    void editDuringLoad()
    {
      if (m_surfaces.empty() || m_editFrames >= 60)
      {
        return;
      }

      const uint32_t i = m_editFrames++;
      const float angle = static_cast<float>(i) * 0.21f;
      const float reach = i % 2 == 0 ? 40.0f : 170.0f;
      const glm::vec3 center(208.0f + reach * std::cos(angle), 48.0f, 208.0f + reach * std::sin(angle));

      m_surfaces.front().source->edit({ center, 9.0f, i % 4 < 2 }, *m_surfaces.front().surface);
    }

    // Once the surfaces have been loaded for a while: one edit beside the camera, and how long it takes to show
    void timeEdit()
    {
      if (m_options.editLoaded < 0.0 || m_timedEditShown || m_after < 30 || m_surfaces.empty())
      {
        return;
      }

      Surface& surface = m_surfaces.front();

      if (!m_timedEdit)
      {
        m_timedEdit = true;
        m_editStart = Clock::now();
        surface.source->edit({ m_eye / CELL_SIZE, static_cast<float>(m_options.editLoaded), false }, *surface.surface);
        std::cout << "edit of " << surface.surface->pendingFraction() << " of the chunks" << std::endl;
        return;
      }

      ++m_timedEditFrames;

      if (surface.surface->pendingFraction() == 0.0f)
      {
        m_timedEditShown = true;
        std::cout << "edit shown after " << m_timedEditFrames << " frames, "
                  << std::chrono::duration<double, std::milli>(Clock::now() - m_editStart).count() << " ms"
                  << std::endl;
      }
    }

    void releaseSurfaces()
    {
      m_released = true;
      std::cout << "releasing mid-load, pending " << m_surfaces.front().surface->pendingFraction() << std::endl;

      for (Surface& surface : m_surfaces)
      {
        m_renderer.getAssetManager()->release(std::move(surface.surface));
      }

      m_surfaces.clear();
    }

    void renderFrame()
    {
      const glm::vec3 ahead(0.0f, -0.25f, m_turned ? -1.0f : 1.0f);
      m_view->setCameraParameters(m_eye, glm::lookAt(m_eye, m_eye + ahead, glm::vec3(0.0f, 1.0f, 0.0f)));

      m_renderer.getLightingManager()->renderLight(m_light);

      for (const Surface& surface : m_surfaces)
      {
        m_renderer.getRenderingManager()->getRenderer3D()->renderVolumeSurface(surface.surface, surface.model);
      }

      m_renderer.render();
      ++m_frameIndex;
    }

    [[nodiscard]] bool loaded() const
    {
      return std::ranges::all_of(m_surfaces, [](const Surface& surface) {
        return surface.surface->pendingFraction() == 0.0f;
      });
    }

    void measure(const Clock::time_point start)
    {
      const Clock::time_point end = Clock::now();
      const double time = millisecondsSinceCreated(end);
      const bool done = m_loadedAt >= 0.0 || (!m_released && loaded());

      m_samples.push_back({ .frame = std::chrono::duration<double, std::milli>(end - start).count(),
                            .loading = !done });
      record();

      for (Surface& surface : m_surfaces)
      {
        observe(surface, time);
      }

      reportNear(time);

      if (done && m_loadedAt < 0.0)
      {
        m_loadedAt = time;
        m_loadedFrame = m_samples.size();
      }

      if (done || m_released)
      {
        ++m_after;
      }
    }

    void reportNear(const double time)
    {
      if (m_nearAt >= 0.0 || m_surfaces.empty())
      {
        return;
      }

      const vke::VolumeSurface& surface = *m_surfaces.front().surface;

      if (surface.pendingFraction(m_eye, 16.0f) == 0.0f)
      {
        m_nearAt = time;
        std::cout << "pendingFraction within 16 reached 0 at " << time << " ms, overall pending "
                  << surface.pendingFraction() << std::endl;
      }
    }

    // The statistics are a few frames old: they belong to the sample of that frame
    void record()
    {
      const vke::FrameStatistics& statistics =
        m_renderer.getRenderingManager()->getProfiler()->getFrameStatistics();

      if (statistics.frameNumber <= WARMUP || statistics.frameNumber - WARMUP > m_samples.size())
      {
        return;
      }

      Sample& sample = m_samples[statistics.frameNumber - WARMUP - 1];
      sample.gpu = statistics.gpu.frameMilliseconds;

      for (const vke::TimingSpan& span : statistics.cpu.spans)
      {
        if (span.name == "Volume surfaces")
        {
          sample.volume = span.durationMilliseconds;
        }
      }

      for (const vke::TimingSpan& span : statistics.gpu.spans)
      {
        if (span.name == "Uploads")
        {
          sample.uploads = span.durationMilliseconds;
        }
      }
    }

    void print() const
    {
      std::cout << std::fixed << std::setprecision(2);

      if (m_loadedAt >= 0.0)
      {
        size_t shown = 0;

        for (const Surface& surface : m_surfaces)
        {
          shown += surface.surface->getDisplayedChunks().size();
        }

        std::cout << "all shown after " << m_loadedAt << " ms, " << m_loadedFrame << " frames\n"
                  << "chunks with a surface " << shown << '\n';
        printRings(m_surfaces, m_eye);
      }

      printPhase(m_samples, true);
      printPhase(m_samples, false);
    }
  };

  [[nodiscard]] inline int run(const int argc,
                               char** argv)
  {
    const std::optional<Options> options = parse(argc, argv);

    if (!options)
    {
      return EXIT_FAILURE;
    }

    Session(*options).run();

    return EXIT_SUCCESS;
  }

} // namespace large

#endif //VKE_TESTS_LARGESCENE_H
