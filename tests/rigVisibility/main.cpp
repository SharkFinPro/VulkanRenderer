// Which skinned rigs a frame can show, themselves or by their shadows. Needs no GPU.
#include "components/renderingManager/renderer3D/skinning/RigVisibility.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec2.hpp>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <random>

namespace {

  int g_failures = 0;

  void check(const bool condition,
             const char* name)
  {
    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  vke::Frustum look(const glm::vec3 from,
                    const glm::vec3 direction)
  {
    return vke::Frustum::fromViewProjection(glm::perspective(glm::radians(60.0f), 1.6f, 0.1f, 100.0f) *
                                            glm::lookAt(from, from + direction, glm::vec3(0.0f, 1.0f, 0.0f)));
  }

  vke::AABB boxAt(const glm::vec3 center,
                  const float half = 1.0f)
  {
    return { .min = center - half, .max = center + half };
  }

  // Looking along -z from the origin
  vke::RigVisibility ahead()
  {
    vke::RigVisibility visibility;
    visibility.addView(look(glm::vec3(0.0f), { 0.0f, 0.0f, -1.0f }));

    return visibility;
  }

  void testViews()
  {
    vke::RigVisibility visibility = ahead();
    check(visibility.shows(boxAt({ 0.0f, 0.0f, -20.0f })), "view: ahead");
    check(!visibility.shows(boxAt({ 0.0f, 0.0f, 20.0f })), "view: not behind");
    check(!visibility.shows(boxAt({ 60.0f, 0.0f, -20.0f })), "view: nor beside");
    check(visibility.shows(boxAt({ 21.0f, 0.0f, -20.0f })), "view: just outside, as it may walk in");
    check(visibility.shows(boxAt(glm::vec3(0.0f))), "view: around the camera");

    visibility.addView(look(glm::vec3(0.0f), { 0.0f, 0.0f, 1.0f }));
    check(visibility.shows(boxAt({ 0.0f, 0.0f, 20.0f })), "view: in the other one");
    check(!visibility.shows(boxAt({ 60.0f, 0.0f, 0.0f })), "view: in neither");

    visibility.showAll();
    check(visibility.shows(boxAt({ 60.0f, 0.0f, 0.0f })), "view: everything may show");

    visibility.clear();
    visibility.addView(look(glm::vec3(0.0f), { 0.0f, 0.0f, -1.0f }));
    check(!visibility.shows(boxAt({ 0.0f, 0.0f, 20.0f })), "view: cleared");
  }

  void testUnknown()
  {
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    constexpr float infinity = std::numeric_limits<float>::infinity();

    vke::RigVisibility visibility = ahead();
    check(visibility.shows(vke::AABB {}), "unknown: no box");
    check(visibility.shows(boxAt(glm::vec3(nan))), "unknown: a box that is not a number");
    check(visibility.shows(boxAt({ 0.0f, 0.0f, 20.0f }, infinity)), "unknown: an endless one");

    visibility.addPositionalLight({ 0.0f, 0.0f, -10.0f }, 0.0f, 1.0f);
    check(visibility.shows(boxAt({ 0.0f, 0.0f, 20.0f })), "unknown: lookups as far as the light");
  }

  void testDirectionalLight()
  {
    const glm::vec3 behind(0.0f, 0.0f, 20.0f);

    vke::RigVisibility visibility = ahead();
    visibility.addDirectionalLight(glm::normalize(glm::vec3(0.0f, -0.2f, -1.0f)), 0.0f);
    check(visibility.shows(boxAt(behind)), "sun: from behind, the shadow falls ahead");

    visibility = ahead();
    visibility.addDirectionalLight(glm::normalize(glm::vec3(0.0f, -0.2f, 1.0f)), 0.0f);
    check(!visibility.shows(boxAt(behind)), "sun: from ahead, it falls behind");
    check(!visibility.shows(boxAt({ 60.0f, 0.0f, -20.0f })), "sun: nor does it turn to the side");

    visibility = ahead();
    visibility.addDirectionalLight({ 0.0f, 0.0f, 1.0f }, 100.0f);
    check(visibility.shows(boxAt(behind)), "sun: where lookups reach far");
  }

  void testPositionalLight()
  {
    vke::RigVisibility visibility = ahead();
    visibility.addPositionalLight({ 0.0f, 0.0f, 30.0f }, 0.0f, 0.0f);
    check(visibility.shows(boxAt({ 0.0f, 0.0f, 20.0f })), "lamp: from behind, the shadow falls ahead");
    check(!visibility.shows(boxAt({ 0.0f, 0.0f, 40.0f })), "lamp: of what is behind it, it does not");

    visibility = ahead();
    visibility.addPositionalLight({ 0.0f, 0.0f, 30.0f }, 15.0f, 0.0f);
    check(!visibility.shows(boxAt({ 0.0f, 0.0f, 20.0f })), "lamp: not where it ends before the view");

    visibility = ahead();
    visibility.addPositionalLight({ 0.0f, 0.0f, -10.0f }, 15.0f, 0.0f);
    check(!visibility.shows(boxAt({ 60.0f, 0.0f, -10.0f })), "lamp: nor what it does not reach");

    visibility = ahead();

    for (size_t i = 0; i <= vke::RigVisibility::s_maxLights; ++i)
    {
      check(!visibility.shows(boxAt({ 0.0f, 0.0f, 40.0f })), "lamp: as many as are asked about");
      visibility.addPositionalLight({ 0.0f, 0.0f, -10.0f }, 5.0f, 0.0f);
    }

    check(visibility.shows(boxAt({ 0.0f, 0.0f, 40.0f })), "lamp: past that, everything may show");
  }

  void testLookupReach()
  {
    check(vke::shadowLookupReach({ .constant = 0.0f, .slope = 0.0f, .normalOffset = 0.0f }, 0.0f) == 2.0f,
          "lookup: between texels");
    check(vke::shadowLookupReach({ .constant = 1.0f, .slope = 2.0f, .normalOffset = 3.0f }, 1.0f) > 36.0f,
          "lookup: with its bias and filter");
  }

  struct Scene {
    glm::mat4 viewProjection { 1.0f };
    vke::AABB box;
    glm::vec3 light { 0.0f };
    float lookup = 0.0f;
    bool directional = false;
  };

  class Random {
  public:
    float unit() { return m_unit(m_engine); }

    glm::vec3 vector()
    {
      const float x = unit();
      const float y = unit();

      return { x, y, unit() };
    }

  private:
    std::mt19937 m_engine { 7 };
    std::uniform_real_distribution<float> m_unit { -1.0f, 1.0f };
  };

  bool isInside(const glm::vec4& clip)
  {
    return glm::abs(clip.x) < clip.w && glm::abs(clip.y) < clip.w && clip.z > 0.0f && clip.z < clip.w;
  }

  // Whether a lookup for a point in the view finds the shadow of one of many points of the box
  bool findsShadow(const Scene& scene,
                   Random& random)
  {
    for (int i = 0; i < 400; ++i)
    {
      const glm::vec3 caster = scene.box.center() + 2.0f * random.vector();
      const glm::vec3 ray = glm::normalize(scene.directional ? scene.light : caster - scene.light);
      const glm::vec3 found = caster + ray * (60.0f * (random.unit() + 1.0f));
      // As far from what it finds as the light allows
      const float off = scene.directional ? scene.lookup
                                          : scene.lookup * glm::length(found - scene.light) / (1.0f + scene.lookup);

      if (isInside(scene.viewProjection * glm::vec4(found + off * glm::normalize(random.vector()), 1.0f)))
      {
        return true;
      }
    }

    return false;
  }

  void testNothingIsMissed()
  {
    Random random;
    int shown = 0;
    int hidden = 0;
    bool missed = false;

    for (int i = 0; i < 4000; ++i)
    {
      const bool directional = i % 2 == 0;
      const glm::mat4 viewProjection = glm::perspective(glm::radians(50.0f), 1.5f, 0.1f, 60.0f) *
                                       glm::lookAt(glm::vec3(0.0f), random.vector() + glm::vec3(0.0f, 0.0f, 0.01f),
                                                   glm::vec3(0.0f, 1.0f, 0.0f));
      const vke::AABB box = boxAt(40.0f * random.vector(), 2.0f);
      const Scene scene {
        .viewProjection = viewProjection,
        .box = box,
        .light = 40.0f * random.vector(),
        .lookup = directional ? 1.5f : 0.05f,
        .directional = directional
      };

      vke::RigVisibility visibility;
      visibility.addView(vke::Frustum::fromViewProjection(viewProjection));

      if (directional)
      {
        visibility.addDirectionalLight(glm::normalize(scene.light), scene.lookup);
      }
      else
      {
        visibility.addPositionalLight(scene.light, 0.0f, scene.lookup);
      }

      const bool shows = visibility.shows(box);
      ++(shows ? shown : hidden);

      missed = missed || (!shows && findsShadow(scene, random));
    }

    check(!missed, "nothing is missed");
    check(shown > 400 && hidden > 400, "nothing is missed: of many that show and many that do not");
  }

} // namespace

int main()
{
  testViews();
  testUnknown();
  testDirectionalLight();
  testPositionalLight();
  testLookupReach();
  testNothingIsMissed();

  if (g_failures == 0)
  {
    std::cout << "rigVisibility: all checks passed\n";
    return EXIT_SUCCESS;
  }

  return EXIT_FAILURE;
}
