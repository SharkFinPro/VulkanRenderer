#ifndef VKE_TESTS_SKYPRESETS_H
#define VKE_TESTS_SKYPRESETS_H

#include <source/components/renderingManager/Sky.h>
#include <glm/vec3.hpp>
#include <array>

// The light a preset's scene stands in, since the sky itself lights nothing
struct PresetLight {
  // The way the light travels; a preset with a disc uses the opposite of the disc's direction instead
  glm::vec3 direction { 0.3f, -1.0f, 0.4f };
  glm::vec3 color { 1.0f, 1.0f, 1.0f };
  float ambient = 0.055f;
  float diffuse = 0.875f;
};

struct SkyPreset {
  // As --preset takes it
  const char* name;
  vke::SkySettings sky;
  PresetLight light;
};

// The engine's own sky
inline SkyPreset dayPreset()
{
  return { .name = "day" };
}

inline SkyPreset sunsetPreset()
{
  return {
    .name = "sunset",
    .sky {
      .zenithColor = { 0.16f, 0.20f, 0.42f },
      .horizonColor = { 0.98f, 0.52f, 0.26f },
      .groundColor = { 0.20f, 0.12f, 0.13f },
      .horizonFalloff = 5.0f,
      .disc {
        .enabled = true,
        .direction = { -0.25f, 0.12f, 1.0f },
        .color = { 1.0f, 0.88f, 0.62f },
        .angularRadiusDegrees = 2.0f,
        .glowIntensity = 0.45f,
        .glowFalloff = 24.0f
      }
    },
    .light { .color = { 1.0f, 0.65f, 0.43f }, .ambient = 0.071f, .diffuse = 0.435f }
  };
}

inline SkyPreset nightPreset()
{
  return {
    .name = "night",
    .sky {
      .zenithColor = { 0.004f, 0.008f, 0.030f },
      .horizonColor = { 0.035f, 0.060f, 0.130f },
      .groundColor = { 0.008f, 0.012f, 0.025f },
      .horizonFalloff = 4.0f,
      .disc {
        .enabled = true,
        .direction = { -0.35f, 0.40f, 1.0f },
        .color = { 0.90f, 0.92f, 1.0f },
        .angularRadiusDegrees = 1.5f,
        .glowIntensity = 0.12f,
        .glowFalloff = 80.0f
      },
      .stars { .enabled = true }
    },
    .light { .color = { 0.64f, 0.73f, 1.0f }, .ambient = 0.012f, .diffuse = 0.062f }
  };
}

inline SkyPreset overcastPreset()
{
  return {
    .name = "overcast",
    .sky {
      .zenithColor = { 0.52f, 0.55f, 0.59f },
      .horizonColor = { 0.76f, 0.78f, 0.80f },
      .groundColor = { 0.42f, 0.43f, 0.44f },
      .horizonFalloff = 2.0f
    },
    .light { .direction = { 0.1f, -1.0f, 0.1f }, .ambient = 0.32f, .diffuse = 0.28f }
  };
}

inline SkyPreset spacePreset()
{
  return {
    .name = "space",
    .sky {
      .zenithColor = glm::vec3(0.0f),
      .horizonColor = glm::vec3(0.0f),
      .groundColor = glm::vec3(0.0f),
      .disc {
        .enabled = true,
        .direction = { 0.30f, 0.35f, 1.0f },
        .angularRadiusDegrees = 0.7f,
        .glowIntensity = 0.6f,
        .glowFalloff = 600.0f
      },
      .stars { .enabled = true, .intensity = 1.5f, .density = 0.12f }
    },
    .light { .ambient = 0.002f, .diffuse = 0.28f }
  };
}

inline SkyPreset alienPreset()
{
  return {
    .name = "alien",
    .sky {
      .zenithColor = { 0.16f, 0.04f, 0.30f },
      .horizonColor = { 0.90f, 0.42f, 0.70f },
      .groundColor = { 0.10f, 0.02f, 0.15f },
      .horizonFalloff = 3.0f,
      .disc {
        .enabled = true,
        .direction = { -0.30f, 0.35f, 1.0f },
        .color = { 0.35f, 0.75f, 0.70f },
        .angularRadiusDegrees = 8.0f,
        .glowIntensity = 0.3f,
        .glowFalloff = 20.0f
      },
      .stars { .enabled = true, .intensity = 0.7f }
    },
    .light { .color = { 0.76f, 1.0f, 0.95f }, .ambient = 0.067f, .diffuse = 0.375f }
  };
}

inline std::array<SkyPreset, 6> createSkyPresets()
{
  return { dayPreset(), sunsetPreset(), nightPreset(), overcastPreset(), spacePreset(), alienPreset() };
}

#endif //VKE_TESTS_SKYPRESETS_H
