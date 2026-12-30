#ifndef VKE_TESTS_BLOCKCOMPRESSION_BLOCKDECODER_H
#define VKE_TESTS_BLOCKCOMPRESSION_BLOCKDECODER_H

#include "components/assets/textures/MipChain.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

// What a GPU makes of BC1 and BC3 blocks, by the formats' definition

using Texel = std::array<int, 4>;

// The 16 texels of a color block, row by row, opaque
[[nodiscard]] inline std::array<Texel, 16> decodeColors(const unsigned char* block,
                                                        const bool alwaysFourColors)
{
  const std::array<int, 2> packed { block[0] | block[1] << 8, block[2] | block[3] << 8 };
  std::array<Texel, 4> palette {};

  for (size_t i = 0; i < 2; ++i)
  {
    const int r = packed[i] >> 11;
    const int g = (packed[i] >> 5) & 63;
    const int b = packed[i] & 31;

    palette[i] = { (r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2), 255 };
  }

  const bool fourColors = alwaysFourColors || packed[0] > packed[1];

  for (size_t channel = 0; channel < 3; ++channel)
  {
    const int a = palette[0][channel];
    const int b = palette[1][channel];

    palette[2][channel] = fourColors ? (2 * a + b) / 3 : (a + b) / 2;
    palette[3][channel] = fourColors ? (a + 2 * b) / 3 : 0;
  }

  palette[2][3] = 255;
  palette[3][3] = 255;

  std::array<Texel, 16> texels {};

  for (size_t i = 0; i < texels.size(); ++i)
  {
    texels[i] = palette[(block[4 + i / 4] >> (2 * (i % 4))) & 3];
  }

  return texels;
}

[[nodiscard]] inline std::array<int, 16> decodeAlphas(const unsigned char* block)
{
  const int a = block[0];
  const int b = block[1];
  std::array<int, 8> palette { a, b, 0, 0, 0, 0, 0, 255 };
  const int steps = a > b ? 7 : 5;

  for (int i = 1; i < steps; ++i)
  {
    palette[static_cast<size_t>(i) + 1] = ((steps - i) * a + i * b) / steps;
  }

  uint64_t indices = 0;

  for (size_t i = 0; i < 6; ++i)
  {
    indices |= static_cast<uint64_t>(block[2 + i]) << (8 * i);
  }

  std::array<int, 16> alphas {};

  for (size_t i = 0; i < alphas.size(); ++i)
  {
    alphas[i] = palette[(indices >> (3 * i)) & 7];
  }

  return alphas;
}

// RGBA8 texels of a level of a compressed chain
[[nodiscard]] inline std::vector<unsigned char> decodeLevel(const vke::MipChain& chain,
                                                            const uint32_t level)
{
  const uint32_t width = vke::mipExtent(chain.getWidth(), level);
  const uint32_t height = vke::mipExtent(chain.getHeight(), level);
  const bool hasAlpha = chain.getFormat() == vke::MipFormat::bc3;
  const vke::TexelBlock block = vke::texelBlock(chain.getFormat());
  std::vector<unsigned char> texels(static_cast<size_t>(width) * height * 4);

  for (uint32_t y = 0; y < height; ++y)
  {
    for (uint32_t x = 0; x < width; ++x)
    {
      const size_t index = static_cast<size_t>(y / 4) * block.count(width) + x / 4;
      const unsigned char* data = chain.getLevel(level) + index * block.bytes;
      const size_t inBlock = (y % 4) * 4 + x % 4;
      Texel texel = decodeColors(hasAlpha ? data + 8 : data, hasAlpha)[inBlock];

      if (hasAlpha)
      {
        texel[3] = decodeAlphas(data)[inBlock];
      }

      std::ranges::transform(texel, texels.begin() + static_cast<std::ptrdiff_t>((static_cast<size_t>(y) * width + x) * 4),
                             [](const int value) { return static_cast<unsigned char>(value); });
    }
  }

  return texels;
}

#endif //VKE_TESTS_BLOCKCOMPRESSION_BLOCKDECODER_H
