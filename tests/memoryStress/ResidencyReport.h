#ifndef VKE_MEMORYSTRESS_RESIDENCYREPORT_H
#define VKE_MEMORYSTRESS_RESIDENCYREPORT_H

#include <source/components/assets/AssetManager.h>
#include <source/components/assets/residency/TextureResidencyManager.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/profiler/FrameStatistics.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string_view>
#include <vector>

// How the engine changed the mip levels of the scene's textures over a run
class ResidencyReport {
public:
  void addFrame(const vke::AssetManager& assets,
                const std::vector<std::shared_ptr<vke::Texture2D>>& textures,
                const vke::FrameStatistics& statistics,
                const uint64_t frameIndex,
                const bool measured)
  {
    m_textures.resize(textures.size());
    m_short = 0;
    m_lacking = 0;

    for (size_t i = 0; i < textures.size(); ++i)
    {
      addTexture(m_textures[i], assets.getTextureResidency(textures[i]), frameIndex);
    }

    // What is missing while the scene appears is counted apart from what is missing in motion
    if (measured)
    {
      m_shortFrames += m_short;
      m_mostShort = std::max(m_mostShort, m_short);
      m_worstShortfall = std::max(m_worstShortfall, m_lacking);
      m_textureFrames += textures.size();
      m_missingFrames += m_short > 0 ? 1 : 0;
    }

    addStatistics(statistics, frameIndex);
  }

  void print() const
  {
    uint32_t refines = 0;
    uint32_t shrinks = 0;
    uint32_t mostChanges = 0;
    uint32_t mostTurns = 0;

    for (const Track& track : m_textures)
    {
      refines += track.refines;
      shrinks += track.shrinks;
      mostChanges = std::max(mostChanges, track.refines + track.shrinks);
      mostTurns = std::max(mostTurns, track.turns);
    }

    constexpr double mebibyte = 1024.0 * 1024.0;

    std::cout << "texture refines: " << refines << ", shrinks: " << shrinks << '\n'
              << "most changes of one texture: " << mostChanges
              << ", of them in the other direction: " << mostTurns << '\n'
              << "last change in frame: " << m_lastChange << '\n'
              << "texture frames below demand after the warmup: " << m_shortFrames << " of " << m_textureFrames
              << ", in " << m_missingFrames
              << " frames, at once " << m_mostShort << ", worst shortfall in levels: " << m_worstShortfall << '\n'
              << "last frame below demand: " << m_lastShort << '\n'
              << "last frame above 90% of the budget: " << m_lastCrowded << '\n'
              << "most memory used MiB: " << static_cast<double>(m_mostUsed) / mebibyte << '\n'
              << "levels withheld at the end: " << m_withheld << '\n'
              << "residency span mean us: " << (m_spans > 0 ? m_spanSum / static_cast<double>(m_spans) * 1000.0 : 0.0)
              << ", max us: " << m_spanMost * 1000.0 << '\n';
  }

private:
  struct Track {
    uint32_t levels = 0;
    bool refined = false;
    uint32_t refines = 0;
    uint32_t shrinks = 0;
    // Gained levels after losing some, or the other way round
    uint32_t turns = 0;
  };

  std::vector<Track> m_textures;
  // Of the frame being added
  uint32_t m_short = 0;
  uint32_t m_lacking = 0;

  uint64_t m_shortFrames = 0;
  uint64_t m_missingFrames = 0;
  uint64_t m_textureFrames = 0;
  uint32_t m_mostShort = 0;
  uint32_t m_worstShortfall = 0;
  uint64_t m_lastChange = 0;
  uint64_t m_lastShort = 0;
  uint64_t m_lastCrowded = 0;
  uint64_t m_mostUsed = 0;
  uint32_t m_withheld = 0;
  double m_spanSum = 0.0;
  double m_spanMost = 0.0;
  uint64_t m_spans = 0;

  void addTexture(Track& track,
                  const vke::TextureResidencyState& state,
                  const uint64_t frameIndex)
  {
    const uint32_t levels = state.residentLevels;

    if (track.levels != 0 && levels != track.levels)
    {
      const bool refined = levels > track.levels;

      track.turns += track.refines + track.shrinks > 0 && refined != track.refined ? 1 : 0;
      (refined ? track.refines : track.shrinks) += 1;
      track.refined = refined;
      m_lastChange = frameIndex;
    }

    track.levels = levels;

    if (const uint32_t demanded = std::min(state.demandedLevels, state.maxLevels); levels < demanded)
    {
      ++m_short;
      m_lacking = std::max(m_lacking, demanded - levels);
      m_lastShort = frameIndex;
    }
  }

  void addStatistics(const vke::FrameStatistics& statistics,
                     const uint64_t frameIndex)
  {
    const auto& memory = statistics.memory;
    const uint64_t used = memory.budgetAvailable ? memory.deviceLocalUsageBytes : memory.engineDeviceLocalBytes;

    m_mostUsed = std::max(m_mostUsed, used);
    m_lastCrowded = used > memory.effectiveBudgetBytes / 10 * 9 ? frameIndex : m_lastCrowded;
    m_withheld = statistics.residency.withheldLevels;

    for (const auto& span : statistics.cpu.spans)
    {
      if (span.name == std::string_view("Texture residency"))
      {
        m_spanSum += span.durationMilliseconds;
        m_spanMost = std::max(m_spanMost, span.durationMilliseconds);
        ++m_spans;
      }
    }
  }
};

#endif //VKE_MEMORYSTRESS_RESIDENCYREPORT_H
