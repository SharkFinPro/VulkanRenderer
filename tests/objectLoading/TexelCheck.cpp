#include "TexelCheck.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/textures/MipChain.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/assets/textures/TextureCompression.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>

bool holdsItsTexels(const vke::AssetManager& assets,
                    const std::shared_ptr<vke::Texture2D>& texture)
{
  constexpr uint32_t anySize = 1 << 16;
  const vke::MipChain held = assets.readTexture(texture);

  // Not what the cache has, which may be what was uploaded
  const vke::TextureSource source {
    .path = texture->getSource().path,
    .compression = texture->isCompressed() ? vke::TextureCompression::fast : vke::TextureCompression::none
  };
  const vke::MipChain made = vke::loadMipChain(source, anySize, vke::Texture2D::getEncoding());

  if (held.getFormat() != made.getFormat() || held.getFinestLevel() < made.getFinestLevel())
  {
    std::cerr << "The texture has another format than its file gives" << std::endl;
    return false;
  }

  for (uint32_t level = held.getFinestLevel(); level < held.getLevelCount(); ++level)
  {
    const uint64_t bytes = vke::mipLevelBytes(held.getWidth(), held.getHeight(), level, held.getFormat());

    if (std::memcmp(held.getLevel(level), made.getLevel(level), static_cast<size_t>(bytes)) != 0)
    {
      std::cerr << "Level " << level << " is not what its file gives" << std::endl;
      return false;
    }
  }

  return true;
}
