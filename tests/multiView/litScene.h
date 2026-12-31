#ifndef MULTIVIEW_LITSCENE_H
#define MULTIVIEW_LITSCENE_H

#include <source/components/assets/AssetManager.h>
#include <source/components/assets/volume/VolumeSurface.h>
#include <source/components/renderingManager/PostProcess.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/components/renderingManager/renderer3D/foliage/Swordfern.h>
#include <source/VulkanEngine.h>
#include <glm/gtc/matrix_transform.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

// --lit: what every view shares under --preview, to see each view's light on it: a volume surface floor below the
// cubes, which they cast their shadows on, a sword fern, and fog. The lights are above, so the shadows fall on it.


// A plane at a constant height in cells
class FloorSource final : public vke::VolumeSource {
public:
  static constexpr float height = 2.5f;

  void fill(const vke::VolumeRegion& region,
            uint32_t,
            std::span<float> distance,
            std::span<uint8_t> material) const override
  {
    const glm::ivec3 size = vke::extent(region);

    for (size_t i = 0; i < distance.size(); ++i)
    {
      const auto y = region.min.y + static_cast<int>(i / static_cast<size_t>(size.x) % static_cast<size_t>(size.y));

      distance[i] = static_cast<float>(y) - height;
      material[i] = 0;
    }
  }

  [[nodiscard]] vke::VolumeRegion bounds() const override
  {
    return { { 0, 0, 0 }, { 41, 5, 41 } };
  }
};

constexpr float floorHeight = -4.5f;

struct LitScene {
  std::shared_ptr<vke::VolumeSurface> floor;
  vke::Swordfern fern;
};

inline LitScene createLitScene(const vke::VulkanEngine& renderer)
{
  const auto assets = renderer.getAssetManager();

  LitScene scene { assets->createVolumeSurface({ .cellSize = 0.5f }, std::make_shared<FloorSource>()) };

  const std::vector<vke::VolumeMaterial> palette {
    { .specular = assets->loadTexture("assets/textures/blank_specular.png") }
  };
  scene.floor->setPalette(palette);
  scene.fern.position = { 2.0f, floorHeight, 0.0f };

  for (const auto& view : renderer.getRenderingManager()->getViews())
  {
    vke::PostProcessSettings settings = view->getPostProcessSettings();
    settings.fog.enabled = true;
    settings.fog.density = 0.03f;
    view->setPostProcessSettings(settings);
  }

  return scene;
}

inline void submitLitScene(const vke::VulkanEngine& renderer,
                           const LitScene& scene)
{
  const auto r3d = renderer.getRenderingManager()->getRenderer3D();

  // The plane lies FloorSource::height cells of 0.5 above the volume's origin
  const float origin = floorHeight - FloorSource::height * 0.5f;

  r3d->renderVolumeSurface(scene.floor, glm::translate(glm::mat4(1.0f), { -10.0f, origin, -8.0f }));
  r3d->renderSwordfern(scene.fern);
}

#endif //MULTIVIEW_LITSCENE_H
