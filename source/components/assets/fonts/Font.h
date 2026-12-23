#ifndef VULKANPROJECT_FONT_H
#define VULKANPROJECT_FONT_H

#include "Utf8.h"
#include <freetype/freetype.h>
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace vke {

  class DescriptorAllocator;
  class DescriptorSet;
  class LogicalDevice;
  class TextureGlyph;

  struct GlyphInfo {
    float u0, v0;
    float u1, v1;
    float width, height;
    float bearingX, bearingY;
    float advance;
  };

  class Font {
  public:
    Font(const std::shared_ptr<LogicalDevice>& logicalDevice,
         const std::string& fileName,
         uint32_t fontSize,
         vk::CommandPool commandPool,
         const std::shared_ptr<DescriptorAllocator>& descriptorAllocator,
         vk::DescriptorSetLayout descriptorSetLayout);

    [[nodiscard]] GlyphInfo* getGlyphInfo(uint32_t codepoint);

    [[nodiscard]] float getMaxGlyphHeight() const;

    [[nodiscard]] vk::DescriptorSet getDescriptorSet(uint32_t currentFrame) const;

  private:
    std::shared_ptr<TextureGlyph> m_glyphTexture;

    std::unordered_map<uint32_t, GlyphInfo> m_glyphMap;

    float m_maxGlyphHeight = 0.0f;

    std::shared_ptr<DescriptorSet> m_descriptorSet;

    static std::vector<uint8_t> loadFontFromFile(const std::string& fileName);

    void createGlyphAtlas(const std::shared_ptr<LogicalDevice>& logicalDevice,
                          vk::CommandPool commandPool,
                          const std::vector<uint8_t>& fontBuffer,
                          uint32_t fontSize);

    static std::vector<FT_ULong> getCharset(FT_Face face);

    static std::vector<uint8_t> createAtlasBuffer(FT_Face face,
                                                  const std::vector<FT_ULong>& charset,
                                                  uint32_t& maxGlyphWidth,
                                                  uint32_t& maxGlyphHeight,
                                                  uint32_t& glyphsPerRow,
                                                  uint32_t& atlasWidth,
                                                  uint32_t& atlasHeight);

    void populateAtlasBuffer(FT_Face face,
                             const std::vector<FT_ULong>& charset,
                             std::vector<uint8_t>& atlasBuffer,
                             uint32_t maxGlyphWidth,
                             uint32_t maxGlyphHeight,
                             uint32_t glyphsPerRow,
                             uint32_t atlasWidth,
                             uint32_t atlasHeight);

    void createDescriptorSet(const std::shared_ptr<LogicalDevice>& logicalDevice,
                             const std::shared_ptr<DescriptorAllocator>& descriptorAllocator,
                             vk::DescriptorSetLayout descriptorSetLayout);
  };

} // vke

#endif //VULKANPROJECT_FONT_H