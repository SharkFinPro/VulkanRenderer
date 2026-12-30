#ifndef VKE_MEMORYSTRESS_COMPRESSIONREPORT_H
#define VKE_MEMORYSTRESS_COMPRESSIONREPORT_H

#include <source/components/profiler/FrameStatistics.h>
#include <algorithm>
#include <cstdint>
#include <iostream>

// How long the engine took to compress the scene's textures, and what the frames cost meanwhile
class CompressionReport {
public:
  void addFrame(const vke::FrameStatistics& statistics,
                const double milliseconds,
                const uint64_t frameIndex,
                const bool warmedUp)
  {
    m_milliseconds += milliseconds;
    m_awaiting = statistics.residency.awaitingCompression;

    if (m_awaiting > 0)
    {
      m_doneFrame = frameIndex + 1;
      m_doneMilliseconds = m_milliseconds;
      m_worst = warmedUp ? std::max(m_worst, milliseconds) : m_worst;
    }
  }

  void print(const vke::FrameStatistics& statistics) const
  {
    constexpr double mebibyte = 1024.0 * 1024.0;

    std::cout << "texture levels compressed MiB: "
              << static_cast<double>(statistics.memory.textureCompressedBytes) / mebibyte << '\n'
              << "textures awaiting compression at the end: " << m_awaiting << '\n';

    if (m_doneFrame > 0)
    {
      std::cout << "textures were compressed until frame: " << m_doneFrame << ", " << m_doneMilliseconds
                << " ms after the first\n"
                << "worst frame from the warmup until then ms: " << m_worst << '\n';
    }
  }

private:
  double m_milliseconds = 0.0;
  uint32_t m_awaiting = 0;
  // The first without any left, 0 if there never were
  uint64_t m_doneFrame = 0;
  double m_doneMilliseconds = 0.0;
  double m_worst = 0.0;
};

#endif //VKE_MEMORYSTRESS_COMPRESSIONREPORT_H
