#include "Renderer2D.h"
#include "components/assets/AssetManager.h"
#include "components/assets/fonts/Font.h"
#include "components/commandBuffer/CommandBuffer.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/pipelines/pipelineManager/PipelineManager.h"
#include "utilities/Buffers.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

namespace {

  constexpr size_t s_minimumInstanceCapacity = 64;

  struct ShapeDraw {
    vke::PipelineType pipeline;
    uint32_t vertexCount;
  };

  // Indexed by Shape2D
  constexpr std::array s_shapeDraws {
    ShapeDraw { vke::PipelineType::rect, 4 },
    ShapeDraw { vke::PipelineType::triangle, 3 },
    ShapeDraw { vke::PipelineType::ellipse, 4 },
    ShapeDraw { vke::PipelineType::font, 4 }
  };

}

namespace vke {
  namespace {
    auto lookupIn(AssetManager& assetManager)
    {
      return [&assetManager](const std::string& name, const uint32_t size) {
        return assetManager.getFont(name, size);
      };
    }
  } // namespace

  Renderer2D::Renderer2D(std::shared_ptr<LogicalDevice> logicalDevice,
                         std::shared_ptr<AssetManager> assetManager)
    : DeviceObject(std::move(logicalDevice)),
      m_assetManager(std::move(assetManager)),
      m_instanceBuffers(m_logicalDevice->getMaxFramesInFlight())
  {}

  void Renderer2D::destroyVulkanObjects()
  {
    m_instanceBuffers.clear();
  }

  void Renderer2D::upload(const uint32_t currentFrame)
  {
    requireActive("Renderer2D::upload");

    if (m_instances.empty())
    {
      return;
    }

    InstanceBuffer& instanceBuffer = m_instanceBuffers[currentFrame];

    reserve(instanceBuffer, m_instances.size());

    std::memcpy(instanceBuffer.mapped, m_instances.data(), m_instances.size() * sizeof(Instance2D));
  }

  void Renderer2D::render(const RenderInfo* renderInfo,
                          const glm::vec2 screenSize,
                          const std::shared_ptr<PipelineManager>& pipelineManager)
  {
    requireActive("Renderer2D::render");

    if (!m_runs.empty())
    {
      drawRuns(pipelineManager, renderInfo, screenSize);
    }

    if (m_shouldDoDots)
    {
      pipelineManager->renderDotsPipeline(renderInfo);
    }
  }

  void Renderer2D::createNewFrame()
  {
    m_transformStack.clear();
    resetMatrix();
    fill(255, 255, 255, 255);

    m_instances.clear();
    m_runs.clear();
    m_frameFonts.clear();
  }

  bool Renderer2D::shouldDoDots() const
  {
    return m_shouldDoDots;
  }

  void Renderer2D::setShouldDoDots(const bool shouldDoDots)
  {
    m_shouldDoDots = shouldDoDots;
  }

  void Renderer2D::fill(const float r,
                        const float g,
                        const float b,
                        const float a)
  {
    m_currentFill = glm::vec4(
      r / 255.0f,
      g / 255.0f,
      b / 255.0f,
      a / 255.0f
    );
  }

  void Renderer2D::rotate(const float angle)
  {
    m_currentTransform *= glm::rotate(glm::mat4(1.0), glm::radians(angle), {0.0f, 0.0f, 1.0f});
  }

  void Renderer2D::translate(const float x,
                             const float y)
  {
    m_currentTransform *= glm::translate(glm::mat4(1.0), {x, y, 0});
  }

  void Renderer2D::scale(const float xy)
  {
    m_currentTransform *= glm::scale(glm::mat4(1.0), glm::vec3(xy));
  }

  void Renderer2D::scale(const float x,
                         const float y)
  {
    m_currentTransform *= glm::scale(glm::mat4(1.0), {x, y, 1});
  }

  void Renderer2D::pushMatrix()
  {
    m_transformStack.push_back(m_currentTransform);
  }

  void Renderer2D::popMatrix()
  {
    if (m_transformStack.empty())
    {
      return;
    }

    m_currentTransform = m_transformStack.back();
    m_transformStack.pop_back();
  }

  void Renderer2D::resetMatrix()
  {
    m_currentTransform = glm::mat4(1.0f);
  }

  void Renderer2D::textFont(const std::string& font)
  {
    m_fontSelection.select(font, m_fontSelection.size(), lookupIn(*m_assetManager));
  }

  void Renderer2D::textFont(const std::string& font,
                            const uint32_t size)
  {
    m_fontSelection.select(font, size, lookupIn(*m_assetManager));
  }

  void Renderer2D::textSize(const uint32_t size)
  {
    m_fontSelection.resize(size, lookupIn(*m_assetManager));
  }

  void Renderer2D::rect(const float x,
                        const float y,
                        const float width,
                        const float height)
  {
    addShape(Shape2D::rect, { x, y, width, height });
  }

  void Renderer2D::triangle(const float x1,
                            const float y1,
                            const float x2,
                            const float y2,
                            const float x3,
                            const float y3)
  {
    addShape(Shape2D::triangle, { x1, y1, x2, y2 }, { x3, y3, 0.0f, 0.0f });
  }

  void Renderer2D::ellipse(const float x,
                           const float y,
                           const float width,
                           const float height)
  {
    addShape(Shape2D::ellipse, { x, y, width, height });
  }

  void Renderer2D::text(const std::string& text,
                        const float x,
                        const float y)
  {
    const std::shared_ptr<Font>& currentFont = m_fontSelection.require("Renderer2D::text");

    const float maxGlyphHeight = currentFont->getMaxGlyphHeight();

    float currentX = x;

    const auto codepoints = decodeUTF8(text);

    const uint32_t font = internFont2D(m_frameFonts, currentFont);

    for (const auto& codepoint : codepoints)
    {
      if (const auto glyphInfo = currentFont->getGlyphInfo(codepoint))
      {
        addShape(Shape2D::glyph,
                 { currentX + glyphInfo->bearingX, y - glyphInfo->bearingY + maxGlyphHeight,
                   glyphInfo->width, glyphInfo->height },
                 { glyphInfo->u0, glyphInfo->v0, glyphInfo->u1, glyphInfo->v1 },
                 font);

        currentX += glyphInfo->advance;
      }
    }
  }

  void Renderer2D::addShape(const Shape2D kind,
                            const glm::vec4& bounds,
                            const glm::vec4& uv,
                            const uint32_t font)
  {
    // Every transform the API makes is a 2D affine one, so these six values are all of the matrix
    const glm::mat4& transform = m_currentTransform;

    m_instances.push_back({
      .axes = { transform[0][0], transform[0][1], transform[1][0], transform[1][1] },
      .translation = { transform[3][0], transform[3][1] },
      .bounds = bounds,
      .uv = uv,
      .color = m_currentFill
    });

    appendShape2D(m_runs, kind, font);
  }

  void Renderer2D::reserve(InstanceBuffer& instanceBuffer,
                           const size_t count) const
  {
    if (count <= instanceBuffer.capacity)
    {
      return;
    }

    // Views of an earlier frame may still read it
    if (instanceBuffer.capacity > 0)
    {
      m_logicalDevice->retireHandles(std::move(instanceBuffer));
    }

    // A failed allocation may have left a buffer, which goes before its memory
    instanceBuffer.buffer.clear();
    instanceBuffer = {};

    const size_t capacity = std::bit_ceil(std::max(count, s_minimumInstanceCapacity));
    const vk::DeviceSize size = capacity * sizeof(Instance2D);

    Buffers::createBuffer(m_logicalDevice, size, vk::BufferUsageFlagBits::eVertexBuffer,
                          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
                          instanceBuffer.buffer, instanceBuffer.memory);

    instanceBuffer.mapped = instanceBuffer.memory.map();
    instanceBuffer.capacity = capacity;
  }

  void Renderer2D::drawRuns(const std::shared_ptr<PipelineManager>& pipelineManager,
                            const RenderInfo* renderInfo,
                            const glm::vec2 screenSize) const
  {
    const auto& commandBuffer = renderInfo->commandBuffer;
    const uint32_t currentFrame = renderInfo->currentFrame;

    constexpr vk::DeviceSize offset = 0;
    commandBuffer->bindVertexBuffers(0, { *m_instanceBuffers[currentFrame].buffer }, offset);

    for (size_t i = 0; i < m_runs.size(); ++i)
    {
      const Draw2DRun& run = m_runs[i];
      const ShapeDraw& shape = s_shapeDraws[static_cast<size_t>(run.kind)];

      if (i == 0 || m_runs[i - 1].kind != run.kind)
      {
        pipelineManager->bindGraphicsPipeline(commandBuffer, shape.pipeline);
      }

      // Every 2D pipeline has the same push constant range, so one push serves them all
      if (i == 0)
      {
        pipelineManager->pushGraphicsPipelineConstants<glm::vec2>(
          commandBuffer, shape.pipeline, vk::ShaderStageFlagBits::eVertex, 0, screenSize);
      }

      if (run.kind == Shape2D::glyph)
      {
        pipelineManager->bindGraphicsPipelineDescriptorSet(
          commandBuffer, shape.pipeline, m_frameFonts[run.font]->getDescriptorSet(currentFrame), 0);
      }

      commandBuffer->draw(shape.vertexCount, run.count, 0, run.first);
    }
  }
} // vke
