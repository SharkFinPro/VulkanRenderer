#include "Font.h"
#include "components/assets/textures/TextureGlyph.h"
#include "components/logicalDevice/LogicalDevice.h"
#include "components/physicalDevice/PhysicalDevice.h"
#include "components/pipelines/descriptorSets/DescriptorSet.h"
#include <freetype/fterrors.h>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace vke {

  namespace {

    using FreeTypeLibrary = std::unique_ptr<FT_LibraryRec_, decltype(&FT_Done_FreeType)>;
    using FreeTypeFace = std::unique_ptr<FT_FaceRec_, decltype(&FT_Done_Face)>;

    std::runtime_error fontFailure(const std::string& fileName,
                                   const std::string& reason)
    {
      return std::runtime_error("Failed to load font " + fileName + ": " + reason);
    }

    std::string freeTypeReason(const std::string& what,
                               const FT_Error error)
    {
      std::string reason = what + " (FreeType error " + std::to_string(error);

      if (const char* text = FT_Error_String(error))
      {
        reason += std::string(", ") + text;
      }

      return reason + ")";
    }

    FreeTypeLibrary createLibrary(const std::string& fileName)
    {
      FT_Library library = nullptr;

      if (const FT_Error error = FT_Init_FreeType(&library))
      {
        throw fontFailure(fileName, freeTypeReason("FreeType did not initialize", error));
      }

      return { library, &FT_Done_FreeType };
    }

    // The buffer must outlive the face
    FreeTypeFace createFace(const FT_Library library,
                            const std::string& fileName,
                            const std::vector<uint8_t>& fontBuffer,
                            const uint32_t fontSize)
    {
      FT_Face newFace = nullptr;

      if (const FT_Error error = FT_New_Memory_Face(library, fontBuffer.data(),
                                                    static_cast<FT_Long>(fontBuffer.size()), 0, &newFace))
      {
        throw fontFailure(fileName, freeTypeReason("not a font FreeType can read", error));
      }

      FreeTypeFace face { newFace, &FT_Done_Face };

      if (const FT_Error error = FT_Set_Pixel_Sizes(face.get(), 0, fontSize))
      {
        throw fontFailure(fileName, freeTypeReason("cannot set the font size " + std::to_string(fontSize), error));
      }

      return face;
    }

    GlyphAtlasLayout measureAtlas(const FT_Face face,
                                  const std::vector<FT_ULong>& charset,
                                  const std::string& fileName,
                                  const uint32_t fontSize,
                                  const uint32_t maxDimension)
    {
      uint32_t maxGlyphWidth = 0;
      uint32_t maxGlyphHeight = 0;
      FT_Error loadError = 0;

      // Sizes each bitmap without rendering it, so that a size far over the limit is refused at once
      for (const FT_ULong charcode : charset)
      {
        if (const FT_Error error = FT_Load_Char(face, charcode, FT_LOAD_BITMAP_METRICS_ONLY))
        {
          loadError = error;
          continue;
        }
        maxGlyphWidth = std::max(maxGlyphWidth, face->glyph->bitmap.width);
        maxGlyphHeight = std::max(maxGlyphHeight, face->glyph->bitmap.rows);
      }

      const GlyphAtlasLayout layout = layoutGlyphAtlas(charset.size(), maxGlyphWidth, maxGlyphHeight);

      if (layout.width == 0 || layout.height == 0)
      {
        const std::string reason = "no glyphs to draw at size " + std::to_string(fontSize);

        throw fontFailure(fileName, loadError ? freeTypeReason(reason, loadError) : reason);
      }

      if (layout.width > maxDimension || layout.height > maxDimension)
      {
        const std::string limit = std::to_string(maxDimension);

        throw fontFailure(fileName, "the glyph atlas at size " + std::to_string(fontSize) + " is " +
                                    std::to_string(layout.width) + " x " + std::to_string(layout.height) +
                                    ", larger than the device's limit of " + limit + " x " + limit);
      }

      return layout;
    }

  } // namespace

  Font::Font(const std::shared_ptr<LogicalDevice>& logicalDevice,
             const std::string& fileName,
             const uint32_t fontSize,
             const vk::CommandPool commandPool,
             const std::shared_ptr<DescriptorAllocator>& descriptorAllocator,
             const vk::DescriptorSetLayout descriptorSetLayout)
  {
    const auto fontBuffer = loadFontFromFile(fileName);

    createGlyphAtlas(logicalDevice, commandPool, fileName, fontBuffer, fontSize);

    createDescriptorSet(logicalDevice, descriptorAllocator, descriptorSetLayout);
  }

  GlyphInfo* Font::getGlyphInfo(const uint32_t codepoint)
  {
    const auto it = findGlyph(m_glyphMap, codepoint);

    return it != m_glyphMap.end() ? &it->second : nullptr;
  }

  float Font::getMaxGlyphHeight() const
  {
    return m_maxGlyphHeight;
  }

  vk::DescriptorSet Font::getDescriptorSet(const uint32_t currentFrame) const
  {
    return m_descriptorSet->getDescriptorSet(currentFrame);
  }

  std::vector<uint8_t> Font::loadFontFromFile(const std::string& fileName)
  {
    errno = 0;
    std::ifstream file(fileName, std::ios::ate | std::ios::binary);

    if (!file.is_open())
    {
      throw fontFailure(fileName, "cannot open the file (" + std::generic_category().message(errno) + ")");
    }

    file.seekg(0);
    std::vector<uint8_t> buffer((std::istreambuf_iterator(file)), std::istreambuf_iterator<char>());

    if (!file)
    {
      throw fontFailure(fileName, "cannot read the file");
    }

    file.close();

    return buffer;
  }

  void Font::createGlyphAtlas(const std::shared_ptr<LogicalDevice>& logicalDevice,
                              const vk::CommandPool commandPool,
                              const std::string& fileName,
                              const std::vector<uint8_t>& fontBuffer,
                              const uint32_t fontSize)
  {
    const uint32_t maxDimension = logicalDevice->getPhysicalDevice()->getDeviceProperties().limits.maxImageDimension2D;

    // The face is declared after the library, so it is released first
    const FreeTypeLibrary library = createLibrary(fileName);
    const FreeTypeFace face = createFace(library.get(), fileName, fontBuffer, fontSize);

    const auto charset = getCharset(face.get());

    const GlyphAtlasLayout layout = measureAtlas(face.get(), charset, fileName, fontSize, maxDimension);

    std::vector<uint8_t> atlasBuffer(layout.width * layout.height, 0);

    populateAtlasBuffer(face.get(), charset, atlasBuffer, layout);

    m_glyphTexture = std::make_shared<TextureGlyph>(
      logicalDevice,
      commandPool,
      atlasBuffer.data(),
      static_cast<uint32_t>(layout.width),
      static_cast<uint32_t>(layout.height)
    );

    m_maxGlyphHeight = static_cast<float>(layout.glyphHeight);
  }

  std::vector<FT_ULong> Font::getCharset(const FT_Face face)
  {
    std::vector<FT_ULong> charset;

    FT_UInt gindex;
    FT_ULong charcode = FT_Get_First_Char(face, &gindex);
    while (gindex != 0)
    {
      charset.push_back(charcode);
      charcode = FT_Get_Next_Char(face, charcode, &gindex);
    }

    return charset;
  }

  void Font::populateAtlasBuffer(const FT_Face face,
                                 const std::vector<FT_ULong>& charset,
                                 std::vector<uint8_t>& atlasBuffer,
                                 const GlyphAtlasLayout& layout)
  {
    const auto atlasWidth = static_cast<uint32_t>(layout.width);
    const auto atlasHeight = static_cast<uint32_t>(layout.height);

    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t currentGlyph = 0;

    for (FT_ULong charcode : charset)
    {
      if (FT_Load_Char(face, charcode, FT_LOAD_RENDER))
      {
        continue;
      }

      const FT_Bitmap& bitmap = face->glyph->bitmap;

      for (uint32_t row = 0; row < bitmap.rows; ++row)
      {
        const uint32_t atlasOffset = (y + row) * atlasWidth + x;
        const uint32_t bitmapOffset = row * bitmap.width;

        if (atlasOffset + bitmap.width <= atlasBuffer.size())
        {
          std::memcpy(&atlasBuffer[atlasOffset], &bitmap.buffer[bitmapOffset], bitmap.width);
        }
      }

      m_glyphMap.emplace(charcode, GlyphInfo {
        .u0 = static_cast<float>(x) / static_cast<float>(atlasWidth),
        .v0 = static_cast<float>(y) / static_cast<float>(atlasHeight),
        .u1 = static_cast<float>(x + bitmap.width) / static_cast<float>(atlasWidth),
        .v1 = static_cast<float>(y + bitmap.rows) / static_cast<float>(atlasHeight),
        .width = static_cast<float>(bitmap.width),
        .height = static_cast<float>(bitmap.rows),
        .bearingX = static_cast<float>(face->glyph->bitmap_left),
        .bearingY = static_cast<float>(face->glyph->bitmap_top),
        .advance = static_cast<float>(face->glyph->advance.x >> 6)
      });

      x += layout.glyphWidth;
      currentGlyph++;

      if (currentGlyph % layout.glyphsPerRow == 0)
      {
        x = 0;
        y += layout.glyphHeight;
      }
    }
  }

  void Font::createDescriptorSet(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                 const std::shared_ptr<DescriptorAllocator>& descriptorAllocator,
                                 vk::DescriptorSetLayout descriptorSetLayout)
  {
    m_descriptorSet = std::make_shared<DescriptorSet>(logicalDevice, descriptorAllocator, descriptorSetLayout);
    m_descriptorSet->updateDescriptorSets([this](const vk::DescriptorSet descriptorSet, [[maybe_unused]] const size_t frame)
    {
      std::vector descriptorWrites{{
        m_glyphTexture->getDescriptorSet(0, descriptorSet)
      }};

      return descriptorWrites;
    });
  }

} // vke