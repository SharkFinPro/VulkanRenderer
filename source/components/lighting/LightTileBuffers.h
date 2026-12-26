#ifndef VKE_LIGHTTILEBUFFERS_H
#define VKE_LIGHTTILEBUFFERS_H

#include "components/logicalDevice/PooledMemory.h"
#include "components/pipelines/uniformBuffers/MappedStorageBuffer.h"
#include "lights/LightTiles.h"
#include <vulkan/vulkan_raii.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace vke {

  class DescriptorSet;
  class LogicalDevice;

  // One view's part of a frame's light tile data
  struct LightTileView {
    uint32_t base;       // Its first word in the buffer, which the shaders are given
    uint32_t groupsX;    // The compute pass's dispatch, none when the view has no ordered light
    uint32_t groupsY;
    uint32_t maskWords;
    vk::BufferCopy copy; // Its input words, from the staging buffer to their place in the buffer
  };

  // A frame's light tile data: the buffers to fill and the set that binds the filled one (binding 0)
  struct LightTileFrame {
    vk::Buffer stagingBuffer;
    vk::Buffer buffer;
    vk::DescriptorSet descriptorSet;
    std::span<const LightTileView> views;
  };

  // The buffers of the light tiles (lights/LightTiles.h), per frame in flight: the CPU writes every view's lists into a
  // staging buffer, which is copied into a device-local one where the compute pass writes the masks, so a shader reads
  // all of a view's data through one binding. Nothing is allocated until a frame first asks for tiles; the buffers grow
  // as the light buffers do, only the current frame's, before anything of the frame records with them.
  class LightTileBuffers {
  public:
    LightTileBuffers(std::shared_ptr<LogicalDevice> logicalDevice,
                     vk::DescriptorPool descriptorPool);

    // Builds each view's lists, in the cameras' order, and writes them for the frame. With no camera it does nothing,
    // and gives the buffers up after many such frames in a row, so lit objects leaving the view and returning don't
    // reallocate them.
    void prepare(uint32_t currentFrame,
                 std::span<const LightTileCamera> cameras,
                 std::span<const LightSphere> points,
                 std::span<const LightSphere> spots);

    // Valid after prepare with at least one camera
    [[nodiscard]] LightTileFrame getFrame(uint32_t currentFrame) const;

    [[nodiscard]] vk::DescriptorSetLayout getDescriptorSetLayout() const;

  private:
    struct DeviceBuffer {
      // The memory is declared before the buffer bound to it, so the buffer is destroyed first
      PooledMemory memory;
      vk::raii::Buffer buffer = nullptr;
      size_t capacity = 0; // In words
    };

    struct Frame {
      MappedStorageBuffer staging;
      DeviceBuffer tiles;
      std::vector<LightTileView> views;
    };

    std::shared_ptr<LogicalDevice> m_logicalDevice;
    std::shared_ptr<DescriptorSet> m_descriptorSet;
    std::vector<Frame> m_frames;
    std::vector<LightTileList> m_lists; // One per view, reused
    uint32_t m_idleFrames = 0;

    void release();

    void reserve(uint32_t currentFrame,
                 size_t stagingWords,
                 size_t words);
  };

} // namespace vke

#endif //VKE_LIGHTTILEBUFFERS_H
