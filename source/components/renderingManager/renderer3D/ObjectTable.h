#ifndef VKE_OBJECTTABLE_H
#define VKE_OBJECTTABLE_H

#include "components/pipelines/uniformBuffers/MappedStorageBuffer.h"
#include <glm/mat3x4.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include <span>

namespace vke {

  class LogicalDevice;

  // One entry of the object table, as the shaders read it (ObjectData in shaders/common/SceneData.glsl, std430).
  struct ObjectData {
    glm::mat4 model;
    // transpose(inverse(mat3(model))), so the shaders never invert a matrix per vertex or fragment; each column is
    // padded to 16 bytes, as std430 lays out a mat3
    glm::mat3x4 normalMatrix;
    // The object's texture scale (xy) and offset (zw), as RenderObject::getTextureTransform; identity for surfaces
    glm::vec4 textureTransform { 1.0f, 1.0f, 0.0f, 0.0f };
    // The 1-based picking id of the submission, or 0 when it is not pickable
    uint32_t pickId;
    // The object's reflectivity, which only the ray traced views' G-buffer reads
    float reflectivity;
    // Per-object bits (ObjectFlags.h)
    uint32_t flags;
    // Texels of the texture with less alpha are cut out by the shaders that cut; 0 cuts nothing
    float alphaCutoff;
  };

  static_assert(sizeof(ObjectData) == 144 && offsetof(ObjectData, textureTransform) == 112 &&
                  offsetof(ObjectData, pickId) == 128,
                "ObjectData must match the std430 layout in SceneData.glsl");

  // The per-frame data the object shaders read through the scene set: the table of object data (binding 0) and the draw
  // slots (binding 2). A draw's first instance indexes the draw slots, whose entry is the object's index in the table,
  // so one instanced draw can cover objects that are not adjacent in the table. Each is a storage buffer per frame in
  // flight, persistently mapped and written by the CPU, so there is no staging copy (MappedStorageBuffer).
  class ObjectTable {
  public:
    // The fewest entries a buffer is made for, so a scene that grows one object at a time doesn't reallocate each frame.
    static constexpr size_t s_minimumCapacity = 256;

    explicit ObjectTable(std::shared_ptr<LogicalDevice> logicalDevice);

    // Makes the frame's buffers hold at least objectCount table entries and slotCount draw slots. Returns whether
    // either buffer was replaced, in which case the frame's descriptor set must be rewritten with getBufferInfo() and
    // getDrawSlotsBufferInfo(). Call it before any command that uses the frame's set is recorded.
    [[nodiscard]] bool reserve(uint32_t frame,
                               size_t objectCount,
                               size_t slotCount);

    // The frame's mapped entries, valid up to the reserved capacity and until the next reserve that returns true.
    [[nodiscard]] ObjectData* getEntries(uint32_t frame) const;

    // The frame's mapped draw slots, with the same validity.
    [[nodiscard]] std::span<uint32_t> getDrawSlots(uint32_t frame) const;

    [[nodiscard]] const vk::DescriptorBufferInfo& getBufferInfo(uint32_t frame) const;

    [[nodiscard]] const vk::DescriptorBufferInfo& getDrawSlotsBufferInfo(uint32_t frame) const;

    // The velocity prepass's previous model matrices, one per table entry, by the same slot. They are made only for the
    // frames that ask: the buffer starts empty, and a frame's is first made by the first reservePrevious. As reserve,
    // returns whether the frame's buffer was replaced, in which case the velocity set must be rewritten with
    // getPreviousModelsBufferInfo().
    [[nodiscard]] bool reservePrevious(uint32_t frame,
                                       size_t objectCount);

    // Retires every frame's previous models buffer, so a scene no view wants velocity of holds none. The next
    // reservePrevious makes it again; calling this with none held does nothing.
    void releasePrevious();

    // The frame's mapped previous models, valid up to the reserved capacity and until the next reservePrevious that
    // returns true. Null until the first reservePrevious.
    [[nodiscard]] glm::mat4* getPreviousModels(uint32_t frame) const;

    [[nodiscard]] const vk::DescriptorBufferInfo& getPreviousModelsBufferInfo(uint32_t frame) const;

    [[nodiscard]] size_t getCapacity(uint32_t frame) const;

    [[nodiscard]] size_t getDrawSlotCapacity(uint32_t frame) const;

    // Another whenever the frame's draw slot buffer was replaced, so that what was written there is gone
    [[nodiscard]] uint64_t getDrawSlotsGeneration(uint32_t frame) const;

    // The SlotChanges frame in which the frame's submission entries, and previous models, were last brought up to date;
    // 0 while its buffer holds none of them.
    [[nodiscard]] uint64_t getEntriesWrittenAt(uint32_t frame) const;

    void setEntriesWrittenAt(uint32_t frame,
                             uint64_t writtenAt);

    [[nodiscard]] uint64_t getPreviousWrittenAt(uint32_t frame) const;

    void setPreviousWrittenAt(uint32_t frame,
                              uint64_t writtenAt);

  private:
    struct Frame {
      MappedStorageBuffer objects;
      MappedStorageBuffer drawSlots;
      MappedStorageBuffer previousModels;
      uint64_t entriesWrittenAt = 0;
      uint64_t previousWrittenAt = 0;
      uint64_t drawSlotsGeneration = 0;
    };

    std::shared_ptr<LogicalDevice> m_logicalDevice;

    std::vector<Frame> m_frames;
  };

} // namespace vke

#endif //VKE_OBJECTTABLE_H
