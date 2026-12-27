// Headless checks of how a ray traced view is drawn (RayQueryShading.h): what the environment variables ask for, and
// what keeps a view on the ray tracing pipeline. No engine, no GPU: ctest runs this.
#include "source/components/renderingManager/renderer3D/RayQueryShading.h"
#include <array>
#include <iostream>
#include <string_view>

namespace {

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const char* name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  using vke::RayQueryBlocker;
  using vke::RayQueryScene;
  using vke::RayTracedPath;

  void checkRequest()
  {
    using vke::requestedRayTracedPath;

    check(requestedRayTracedPath(nullptr, nullptr) == RayTracedPath::rayQueryGBuffer, "on by default");
    check(requestedRayTracedPath("1", nullptr) == RayTracedPath::rayQueryGBuffer, "1 keeps it on");
    check(requestedRayTracedPath("0", nullptr) == RayTracedPath::pipeline, "0 turns it off");
    check(requestedRayTracedPath(nullptr, "1") == RayTracedPath::rayQueryPrimary, "primary ray queries when asked");
    check(requestedRayTracedPath(nullptr, "0") == RayTracedPath::rayQueryGBuffer, "primary ray queries are off at 0");
    check(requestedRayTracedPath("0", "1") == RayTracedPath::pipeline, "off wins over primary ray queries");
  }

  // Each thing that keeps a view on the pipeline, and whether it also does so without a G-buffer
  struct Case {
    bool RayQueryScene::* field;
    RayQueryBlocker blocker;
    bool blocksPrimary;
  };

  constexpr std::array<Case, 8> cases {{
    { &RayQueryScene::cloud, RayQueryBlocker::cloud, true },
    { &RayQueryScene::foliage, RayQueryBlocker::foliage, true },
    { &RayQueryScene::volumeSurfaces, RayQueryBlocker::volumeSurface, true },
    { &RayQueryScene::refraction, RayQueryBlocker::refraction, true },
    { &RayQueryScene::tooManyLights, RayQueryBlocker::tooManyLights, true },
    { &RayQueryScene::forwardObjects, RayQueryBlocker::forwardObject, false },
    { &RayQueryScene::mirroredObjects, RayQueryBlocker::mirroredObject, false },
    { &RayQueryScene::reflectivityOutOfRange, RayQueryBlocker::reflectivityRange, false }
  }};

  void checkChoice()
  {
    using vke::chooseRayTracedPath;

    for (const RayTracedPath requested : { RayTracedPath::rayQueryGBuffer, RayTracedPath::rayQueryPrimary })
    {
      const auto plain = chooseRayTracedPath(requested, {});

      check(plain.path == requested && plain.blocker == RayQueryBlocker::none, "a plain scene takes what is asked");

      for (const Case& entry : cases)
      {
        RayQueryScene scene;
        scene.*entry.field = true;

        const bool blocks = entry.blocksPrimary || requested == RayTracedPath::rayQueryGBuffer;
        const auto choice = chooseRayTracedPath(requested, scene);

        check(choice.path == (blocks ? RayTracedPath::pipeline : requested), "the path a scene allows");
        check(choice.blocker == (blocks ? entry.blocker : RayQueryBlocker::none), "the reason given");
      }
    }

    const auto off = chooseRayTracedPath(RayTracedPath::pipeline, {});

    check(off.path == RayTracedPath::pipeline && off.blocker == RayQueryBlocker::switchedOff, "switched off");
  }

  void checkDescriptions()
  {
    const std::string_view cloud = vke::describeRayTracedChoice({ RayTracedPath::pipeline, RayQueryBlocker::cloud });
    const std::string_view gbuffer = vke::describeRayTracedChoice({ RayTracedPath::rayQueryGBuffer });
    const std::string_view primary = vke::describeRayTracedChoice({ RayTracedPath::rayQueryPrimary });

    check(cloud.find("cloud") != std::string_view::npos, "a fallback names its reason");
    check(gbuffer.find("G-buffer") != std::string_view::npos, "the G-buffer path is named");
    check(primary.find("ray queries") != std::string_view::npos && primary != gbuffer, "the primary path is named");
  }

} // namespace

int main()
{
  checkRequest();
  checkChoice();
  checkDescriptions();

  std::cout << (g_checks - g_failures) << '/' << g_checks << " checks passed\n";

  return g_failures == 0 ? 0 : 1;
}
