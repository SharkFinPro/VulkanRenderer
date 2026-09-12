#ifndef VKE_GENERATEDTEXTURES_H
#define VKE_GENERATEDTEXTURES_H

#include <cstdint>
#include <vector>

namespace vke {

  // RGBA8 pixel data for a texture the engine builds for itself.
  struct GeneratedTexture {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> pixels;
  };

  // Computed rather than shipped as image files: none of these is content, so a
  // binary would only be a derived artifact nothing in the repo could reproduce.
  namespace GeneratedTextures {

    // Tangent-space (0, 0, 1). Bound where a material declares no normal map, so
    // the shaders sample unconditionally instead of branching.
    GeneratedTexture flatNormal();

    // White, because an ORM map *multiplies* the material's scalar factors --
    // the multiplicative identity, not a plausible default appearance.
    GeneratedTexture neutralOrm();

    // Penner's pre-integrated subsurface scattering. **U is N.L remapped to
    // 0..1, V is curvature**, and the table already folds in the N.L falloff, so
    // unlike the Lambert branch it must not be multiplied by N.L again.
    //
    // **`MAX_CURVATURE` must match `MAX_SKIN_CURVATURE` in PBR.glsl** -- the
    // shader picks a row with it, so a mismatch silently reads the wrong one.
    GeneratedTexture skinLut();

  } // namespace GeneratedTextures

} // namespace vke

#endif //VKE_GENERATEDTEXTURES_H
