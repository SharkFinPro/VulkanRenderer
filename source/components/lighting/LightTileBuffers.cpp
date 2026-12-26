#include "LightTileBuffers.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include "utilities/BufferGrowth.h"
#include "utilities/Buffers.h"
#include <utility>

namespace {

  // The fewest words a buffer is made for
  constexpr size_t minimumWords = 1024;

  // The frames in a row without a view that reads tiles after which the buffers are given up
  constexpr uint32_t idleFramesKept = 120;

  // Where a view's data goes, its input words starting at stagingWords of the staging buffer and words of the other
  vke::LightTileView viewOf(const vke::LightTileList& list,
                            const vke::LightTileCamera& camera,
                            const size_t stagingWords,
                            const size_t words)
  {
    const uint32_t maskWords = vke::lightMaskWords(list.orderedCount());
    const auto groups = [maskWords](const uint32_t pixels) {
      return maskWords == 0 ? 0 : (vke::lightTileCount(pixels) + vke::s_lightTileGroup - 1) / vke::s_lightTileGroup;
    };

    return {
      .base = static_cast<uint32_t>(words),
      .groupsX = groups(camera.width),
      .groupsY = groups(camera.height),
      .maskWords = maskWords,
      .copy = {
        .srcOffset = stagingWords * sizeof(uint32_t),
        .dstOffset = words * sizeof(uint32_t),
        .size = list.inputWords() * sizeof(uint32_t)
      }
    };
  }

  constexpr vk::DescriptorSetLayoutBinding lightTilesLayout {
    .binding = 0,
    .descriptorType = vk::DescriptorType::eStorageBuffer,
    .descriptorCount = 1,
    .stageFlags = vk::ShaderStageFlagBits::eCompute | vk::ShaderStageFlagBits::eFragment
  };

}

namespace vke {

  LightTileBuffers::LightTileBuffers(std::shared_ptr<LogicalDevice> logicalDevice,
                                     const vk::DescriptorPool descriptorPool)
    : m_logicalDevice(std::move(logicalDevice))
  {
    m_descriptorSet = std::make_shared<DescriptorSet>(m_logicalDevice, descriptorPool,
                                                      std::vector{ lightTilesLayout });
    m_frames.resize(m_logicalDevice->getMaxFramesInFlight());
  }

  void LightTileBuffers::prepare(const uint32_t currentFrame,
                                 const std::span<const LightTileCamera> cameras,
                                 const std::span<const LightSphere> points,
                                 const std::span<const LightSphere> spots)
  {
    if (cameras.empty())
    {
      m_frames[currentFrame].views.clear();

      if (m_idleFrames < idleFramesKept && ++m_idleFrames == idleFramesKept)
      {
        release();
      }

      return;
    }

    m_idleFrames = 0;

    if (m_lists.size() < cameras.size())
    {
      m_lists.resize(cameras.size());
    }

    Frame& frame = m_frames[currentFrame];
    frame.views.clear();

    size_t stagingWords = 0;
    size_t words = 0;

    for (size_t i = 0; i < cameras.size(); ++i)
    {
      m_lists[i].build(cameras[i], points, spots);
      frame.views.push_back(viewOf(m_lists[i], cameras[i], stagingWords, words));

      stagingWords += m_lists[i].inputWords();
      words += m_lists[i].inputWords() + m_lists[i].maskWords();
    }

    reserve(currentFrame, stagingWords, words);

    auto* staging = frame.staging.data<uint32_t>();

    for (size_t i = 0; i < cameras.size(); ++i)
    {
      m_lists[i].write({ staging + frame.views[i].copy.srcOffset / sizeof(uint32_t), m_lists[i].inputWords() });
    }
  }

  LightTileFrame LightTileBuffers::getFrame(const uint32_t currentFrame) const
  {
    const Frame& frame = m_frames[currentFrame];

    return {
      .stagingBuffer = frame.staging.getBufferInfo().buffer,
      .buffer = *frame.tiles.buffer,
      .descriptorSet = m_descriptorSet->getDescriptorSet(currentFrame),
      .views = frame.views
    };
  }

  vk::DescriptorSetLayout LightTileBuffers::getDescriptorSetLayout() const
  {
    return m_descriptorSet->getDescriptorSetLayout();
  }

  void LightTileBuffers::release()
  {
    for (Frame& frame : m_frames)
    {
      frame.views.clear();
      frame.staging.release(*m_logicalDevice);

      if (frame.tiles.capacity > 0)
      {
        m_logicalDevice->retireHandles(std::exchange(frame.tiles, {}));
      }
    }
  }

  void LightTileBuffers::reserve(const uint32_t currentFrame,
                                 const size_t stagingWords,
                                 const size_t words)
  {
    Frame& frame = m_frames[currentFrame];

    static_cast<void>(frame.staging.reserve(m_logicalDevice, stagingWords, sizeof(uint32_t), minimumWords,
                                            vk::BufferUsageFlagBits::eTransferSrc));

    if (words <= frame.tiles.capacity)
    {
      return;
    }

    DeviceBuffer tiles;
    tiles.capacity = grownCapacity(frame.tiles.capacity, words, minimumWords);
    requireStorageRange(tiles.capacity, sizeof(uint32_t),
                        m_logicalDevice->getPhysicalDevice()->getDeviceProperties().limits.maxStorageBufferRange,
                        "light tiles");

    Buffers::createPooledBuffer(m_logicalDevice, tiles.capacity * sizeof(uint32_t),
                                vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst,
                                vk::MemoryPropertyFlagBits::eDeviceLocal, tiles.buffer, tiles.memory);

    if (frame.tiles.capacity > 0)
    {
      m_logicalDevice->retireHandles(std::move(frame.tiles));
    }

    frame.tiles = std::move(tiles);

    const vk::DescriptorBufferInfo bufferInfo { .buffer = *frame.tiles.buffer, .offset = 0, .range = vk::WholeSize };

    m_descriptorSet->updateDescriptorSet(currentFrame, [&bufferInfo](const vk::DescriptorSet set, const size_t) {
      return std::array { vk::WriteDescriptorSet {
        .dstSet = set,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .pBufferInfo = &bufferInfo
      } };
    });
  }

} // namespace vke
