#ifndef VULKANPROJECT_RENDERER2D_H
#define VULKANPROJECT_RENDERER2D_H

#include "Draw2DRuns.h"
#include "components/logicalDevice/DeviceObject.h"
#include "components/pipelines/implementations/vertexInputs/Instance2D.h"
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec4.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <string>
#include <vector>

namespace vke {

  class AssetManager;
  class Font;
  class PipelineManager;
  struct RenderInfo;

  class Renderer2D final : public DeviceObject {
  public:
    Renderer2D(std::shared_ptr<LogicalDevice> logicalDevice,
               std::shared_ptr<AssetManager> assetManager);

    // Copies the frame's shapes into its instance buffer; once per frame, before any view is recorded.
    void upload(uint32_t currentFrame);

    // Draws the uploaded shapes in call order, then the dots if wanted.
    void render(const RenderInfo* renderInfo,
                glm::vec2 screenSize,
                const std::shared_ptr<PipelineManager>& pipelineManager);

    void createNewFrame();

    [[nodiscard]] bool shouldDoDots() const;

    void setShouldDoDots(bool shouldDoDots);

    void fill(float r,
              float g,
              float b,
              float a = 255.0f);

    void rotate(float angle);

    void translate(float x,
                   float y);

    void scale(float xy);

    void scale(float x,
               float y);

    void pushMatrix();

    void popMatrix();

    void resetMatrix();

    void textFont(const std::string& font);

    void textFont(const std::string& font,
                  uint32_t size);

    void textSize(uint32_t size);

    void rect(float x,
              float y,
              float width,
              float height);

    void triangle(float x1,
                  float y1,
                  float x2,
                  float y2,
                  float x3,
                  float y3);

    void ellipse(float x,
                 float y,
                 float width,
                 float height);

    void text(const std::string& text,
              float x,
              float y);

  protected:
    void destroyVulkanObjects() override;

  private:
    // One frame in flight's host-visible, persistently mapped instances. The memory is declared first, so the buffer
    // is destroyed before it.
    struct InstanceBuffer {
      vk::raii::DeviceMemory memory = nullptr;
      vk::raii::Buffer buffer = nullptr;
      void* mapped = nullptr;
      size_t capacity = 0;
    };

    std::shared_ptr<AssetManager> m_assetManager;

    glm::vec4 m_currentFill = glm::vec4(1.0f, 1.0f, 1.0f, 1.0f);

    glm::mat4 m_currentTransform = glm::mat4(1.0f);

    std::vector<glm::mat4> m_transformStack;

    // The frame's shapes in call order, the runs they are drawn in and the fonts those runs name
    std::vector<Instance2D> m_instances;
    std::vector<Draw2DRun> m_runs;
    std::vector<std::shared_ptr<Font>> m_frameFonts;

    // Indexed by frame in flight
    std::vector<InstanceBuffer> m_instanceBuffers;

    std::shared_ptr<Font> m_currentFont;
    std::string m_currentFontName;
    uint32_t m_currentFontSize = 12;

    bool m_shouldDoDots = false;

    void updateCurrentFont();

    void addShape(Shape2D kind,
                  const glm::vec4& bounds,
                  const glm::vec4& uv = glm::vec4(0.0f),
                  uint32_t font = 0);

    // Grows the buffer to hold count instances, retiring the one it replaces
    void reserve(InstanceBuffer& instanceBuffer,
                 size_t count) const;

    void drawRuns(const std::shared_ptr<PipelineManager>& pipelineManager,
                  const RenderInfo* renderInfo,
                  glm::vec2 screenSize) const;
  };
} // vke

#endif //VULKANPROJECT_RENDERER2D_H