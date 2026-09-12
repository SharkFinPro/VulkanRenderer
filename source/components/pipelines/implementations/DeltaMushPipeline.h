#ifndef VKE_DELTAMUSHPIPELINE_H
#define VKE_DELTAMUSHPIPELINE_H

#include "../ComputePipeline.h"
#include <vulkan/vulkan_raii.hpp>
#include <memory>

namespace vke {

  class CommandBuffer;

  // Delta Mush over a skinned submesh: smooths the posed surface, then puts the
  // shape back from an offset recorded at bind pose.
  //
  // One pipeline for all four stages behind a `mode` push constant, because the
  // bake and the apply must measure against the same smoothed buffer or the bind
  // pose stops reproducing itself. Shader: `shaders/compute/DeltaMush.comp`.
  //
  // Runs between SkinningPipeline and SmoothNormalsPipeline: it filters the
  // positions skinning wrote, and the normals pass measures against what it
  // leaves behind.
  class DeltaMushPipeline final : public ComputePipeline {
  public:
    // Matches the push block in DeltaMush.comp.
    struct Push {
      uint32_t vertexCount;
      uint32_t mode;
    };

    // Must match the MODE_* defines in the shader.
    enum class Mode : uint32_t {
      seed = 0,
      smooth = 1,
      bake = 2,
      apply = 3
    };

    // The filter's cut-off: too few and a joint creases at one ring of vertices,
    // too many and it couples parts of a body that should not feel each other.
    //
    // **A count of passes, so its reach is in vertices, not metres** -- about
    // sqrt(n) rings, which makes a model's tessellation decide what this number
    // means. 30 spans roughly 70 mm of skin at a 10 mm vertex spacing.
    static constexpr uint32_t DEFAULT_ITERATIONS = 30;

    // `iterations` must be even: the smoothing ping-pongs between two buffers,
    // and an odd count leaves the result in the one the bake and apply stages
    // do not read. Throws std::invalid_argument otherwise.
    DeltaMushPipeline(const std::shared_ptr<LogicalDevice>& logicalDevice,
                      vk::DescriptorSetLayout submeshLayout,
                      uint32_t iterations = DEFAULT_ITERATIONS);

    void bind(const CommandBuffer& commandBuffer) const;

    void dispatch(const CommandBuffer& commandBuffer,
                  vk::DescriptorSet descriptorSet,
                  uint32_t vertexCount,
                  Mode mode) const;

    [[nodiscard]] uint32_t getIterations() const;

    // Must match local_size_x in the shader.
    static constexpr uint32_t GROUP_SIZE = 256;

    // The bindings DeltaMush.comp declares, so the owner and the shader cannot
    // disagree about them.
    [[nodiscard]] static std::vector<vk::DescriptorSetLayoutBinding> layoutBindings();

  private:
    uint32_t m_iterations = DEFAULT_ITERATIONS;
  };

} // namespace vke

#endif //VKE_DELTAMUSHPIPELINE_H
