#ifndef VKE_MEMORYSTRESS_GEOMETRYREPORT_H
#define VKE_MEMORYSTRESS_GEOMETRYREPORT_H

#include <source/components/assets/objects/Model.h>
#include <source/components/profiler/FrameStatistics.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <memory>
#include <vector>

// How the engine changed which levels of detail of the scene's models the GPU holds over a run
class GeometryReport {
public:
  using Models = std::vector<std::shared_ptr<vke::Model>>;

  void addFrame(const Models& models,
                const vke::FrameStatistics& statistics,
                const uint64_t frameIndex,
                const bool measured)
  {
    m_levels.resize(models.size(), s_unknown);

    for (size_t i = 0; i < models.size(); ++i)
    {
      const uint32_t level = models[i]->getFinestResidentLevel();

      if (m_levels[i] != s_unknown && level != m_levels[i])
      {
        (level < m_levels[i] ? m_refines : m_shrinks) += 1;
        m_lastChange = frameIndex;
      }

      m_levels[i] = level;
    }

    const uint32_t coarser = statistics.residency.coarserObjects;

    if (coarser > 0)
    {
      m_lastCoarser = frameIndex;
      m_coarserFrames += measured ? 1 : 0;
      m_mostCoarser = std::max(m_mostCoarser, coarser);
    }

    if (measured)
    {
      m_leastResident = std::min(m_leastResident, statistics.memory.geometryResidentBytes);
    }
  }

  void print(const Models& models,
             const vke::FrameStatistics& statistics) const
  {
    constexpr double mebibyte = 1024.0 * 1024.0;

    size_t whole = 0;
    size_t failed = 0;

    for (const auto& model : models)
    {
      const auto status = model->getResidentLevelsStatus();

      whole += model->getFinestResidentLevel() == 0 ? 1 : 0;
      failed += status == vke::ResidentLevelsStatus::sourceFailed ? 1 : 0;
    }

    std::cout << "geometry resident MiB: " << static_cast<double>(statistics.memory.geometryResidentBytes) / mebibyte
              << ", at least " << static_cast<double>(m_leastResident) / mebibyte << '\n'
              << "geometry in all MiB: " << static_cast<double>(statistics.memory.geometryFullBytes) / mebibyte << '\n'
              << "whole models: " << whole << " of " << models.size() << ", unreadable: " << failed << '\n'
              << "model refines: " << m_refines << ", shrinks: " << m_shrinks << ", last in frame " << m_lastChange
              << '\n'
              << "frames with objects coarser than chosen: " << m_coarserFrames << " after the warmup, at most "
              << m_mostCoarser << " objects, last in frame " << m_lastCoarser << '\n';
  }

private:
  static constexpr uint32_t s_unknown = UINT32_MAX;

  std::vector<uint32_t> m_levels;
  uint32_t m_refines = 0;
  uint32_t m_shrinks = 0;
  uint64_t m_lastChange = 0;
  uint64_t m_lastCoarser = 0;
  uint64_t m_coarserFrames = 0;
  uint32_t m_mostCoarser = 0;
  uint64_t m_leastResident = UINT64_MAX;
};

#endif //VKE_MEMORYSTRESS_GEOMETRYREPORT_H
