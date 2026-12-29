#ifndef VKE_MEMORYSTRESS_LODREPORT_H
#define VKE_MEMORYSTRESS_LODREPORT_H

#include <source/components/assets/objects/Model.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/utilities/LodSelection.h>
#include <glm/glm.hpp>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <vector>

// What memoryStress reports of the models' levels of detail: when they were ready, what is drawn, and how often the
// drawn level changes

class LodReport {
public:
  using Objects = std::vector<std::shared_ptr<vke::RenderObject>>;
  using Models = std::vector<std::shared_ptr<vke::Model>>;

  LodReport() = default;

  // Call after each frame; camera is what the frame was drawn with
  void addFrame(const Objects& objects,
                const Models& models,
                const vke::LodCamera& camera,
                const uint64_t frameIndex)
  {
    if (!m_readyFrame && std::ranges::all_of(models, [](const auto& model) { return model->getLodCount() > 0; }))
    {
      m_readyFrame = frameIndex;
      m_readySeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_start).count();
    }

    if (!m_readyFrame)
    {
      return;
    }

    m_levels.resize(objects.size());

    for (size_t i = 0; i < objects.size(); ++i)
    {
      countSwitches(*objects[i], camera, m_levels[i]);
    }

    ++m_countedFrames;
  }

  void print(const Objects& objects) const
  {
    if (!m_readyFrame)
    {
      std::cout << "levels of detail: none, or not ready for every model\n";
      return;
    }

    std::map<uint32_t, size_t> drawn;
    Switches total;
    uint64_t most = 0;

    for (size_t i = 0; i < m_levels.size(); ++i)
    {
      ++drawn[objects[i]->getLodState().level];
      total.kept += m_levels[i].switches.kept;
      total.nearest += m_levels[i].switches.nearest;
      most = std::max(most, m_levels[i].switches.kept);
    }

    std::cout << "levels of detail ready in frame: " << *m_readyFrame << " (" << m_readySeconds << " s)\n"
              << "objects by level:";

    for (const auto& [level, count] : drawn)
    {
      std::cout << ' ' << level << ':' << count;
    }

    const double objectSeconds = static_cast<double>(m_countedFrames * m_levels.size()) / 60.0;

    std::cout << "\nlevel switches: " << total.kept << " in " << m_countedFrames << " frames, at most " << most
              << " for one object, " << static_cast<double>(total.kept) / objectSeconds
              << " per object and second at 60 frames per second\n"
              << "level switches without hysteresis: " << total.nearest << '\n';
  }

private:
  struct Switches {
    // Of the level drawn, and of the one a choice from the frame alone would draw
    uint64_t kept = 0;
    uint64_t nearest = 0;
  };

  struct Levels {
    std::optional<uint32_t> kept;
    std::optional<uint32_t> nearest;
    Switches switches;
  };

  static void countSwitches(const vke::RenderObject& object,
                            const vke::LodCamera& camera,
                            Levels& levels)
  {
    const glm::mat4 matrix = object.getModelMatrix();
    const vke::Model& model = *object.getModel();
    const float allowed = vke::allowedLodErrorSquared(camera, vke::transformAABB(model.getBounds(), matrix));
    const uint32_t nearest = vke::coarsestLod(model.getLodErrorsSquared(), allowed / vke::largestScaleSquared(matrix));
    const uint32_t kept = object.getLodState().level;

    levels.switches.kept += levels.kept && *levels.kept != kept ? 1u : 0u;
    levels.switches.nearest += levels.nearest && *levels.nearest != nearest ? 1u : 0u;
    levels.kept = kept;
    levels.nearest = nearest;
  }

  std::chrono::steady_clock::time_point m_start = std::chrono::steady_clock::now();
  std::optional<uint64_t> m_readyFrame;
  double m_readySeconds = 0.0;
  uint64_t m_countedFrames = 0;
  std::vector<Levels> m_levels;
};

#endif //VKE_MEMORYSTRESS_LODREPORT_H
