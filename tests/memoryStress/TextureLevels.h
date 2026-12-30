#ifndef VKE_MEMORYSTRESS_TEXTURELEVELS_H
#define VKE_MEMORYSTRESS_TEXTURELEVELS_H

#include <source/components/assets/AssetManager.h>
#include <source/components/assets/textures/Texture2D.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <vector>

// Changes how many mip levels the textures hold while frames are rendered, and measures those frames
class TextureLevels {
public:
  struct Script {
    // Frames before this one are not measured
    uint32_t warmup = 0;
    // The frame that asks for every level of every texture, 0 for none
    uint32_t refineAt = 0;
    // Every how many frames each texture is asked for another number of levels, 0 for never
    uint32_t cycle = 0;
    // The frame from which a cycle asks for every level again and stays there
    uint64_t settleAt = std::numeric_limits<uint64_t>::max();
  };

  explicit TextureLevels(const Script& script)
    : m_script(script)
  {
  }

  void update(vke::AssetManager& assets,
              const std::vector<std::shared_ptr<vke::Texture2D>>& textures,
              const uint64_t frameIndex)
  {
    const bool settle = m_script.cycle > 0 && frameIndex >= m_script.settleAt;

    if (settle ? !m_settled : m_script.refineAt > 0 && frameIndex == m_script.refineAt)
    {
      m_settled = settle;
      ask(assets, textures, [](const vke::Texture2D& texture, size_t) { return texture.getMipLevels(); });
    }
    else if (!settle && m_script.cycle > 0 && frameIndex % m_script.cycle == 0)
    {
      const uint64_t turn = frameIndex / m_script.cycle;

      ask(assets, textures, [turn](const vke::Texture2D& texture, const size_t index) {
        const uint32_t floor = texture.getFloorMipLevels();

        return floor + static_cast<uint32_t>((turn * 3 + index) % (texture.getMipLevels() - floor + 1));
      });
    }

    const bool changed = m_changing;

    m_changing = std::ranges::any_of(textures, [&assets](const auto& texture) {
      return assets.isChangingResidentMips(texture);
    });

    if (changed && !m_changing)
    {
      m_changeSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_requestTime).count();
    }
  }

  void addFrame(const double milliseconds,
                const uint64_t frameIndex)
  {
    if (m_changing && frameIndex >= m_script.warmup)
    {
      m_frames.push_back(milliseconds);
    }
  }

  // Of the frames in which a texture was changing
  [[nodiscard]] std::vector<double>& getFrames()
  {
    return m_frames;
  }

  // At the end of a run: whether each texture holds what it was last asked for, which one still changing does not
  [[nodiscard]] bool check(const std::vector<std::shared_ptr<vke::Texture2D>>& textures) const
  {
    size_t wrong = 0;

    for (size_t i = 0; i < m_asked.size(); ++i)
    {
      const bool changing = textures[i]->getResidentMipsStatus() == vke::ResidentMipsStatus::changing;

      wrong += changing || textures[i]->getResidentMipLevels() != m_asked[i] ? 1 : 0;
    }

    if (wrong > 0)
    {
      std::cerr << wrong << " textures do not hold the mip levels they were asked for" << std::endl;
    }

    return wrong == 0;
  }

  void print() const
  {
    std::cout << "texture level requests: " << m_requests << '\n'
              << "frames with changing textures after the warmup: " << m_frames.size()
              << (m_changing ? " (not done)" : "") << '\n'
              << "seconds from the last request that completed until it had: " << m_changeSeconds << '\n';
  }

private:
  Script m_script;
  std::vector<uint32_t> m_asked;
  std::vector<double> m_frames;
  uint64_t m_requests = 0;
  bool m_settled = false;
  bool m_changing = false;
  std::chrono::steady_clock::time_point m_requestTime;
  double m_changeSeconds = 0.0;

  template <typename F>
  void ask(vke::AssetManager& assets,
           const std::vector<std::shared_ptr<vke::Texture2D>>& textures,
           F&& levels)
  {
    m_asked.resize(textures.size());
    m_requestTime = std::chrono::steady_clock::now();

    for (size_t i = 0; i < textures.size(); ++i)
    {
      m_asked[i] = levels(*textures[i], i);
      assets.setResidentMips(textures[i], m_asked[i]);
    }

    m_requests += textures.size();
  }
};

#endif //VKE_MEMORYSTRESS_TEXTURELEVELS_H
