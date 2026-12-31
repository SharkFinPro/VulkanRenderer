// Headless checks of how a ray traced view is drawn (RayQueryShading.h): what the environment variables ask for, and
// what keeps a view on the ray tracing pipeline or off the G-buffer. No engine, no GPU: ctest runs this.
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
  using vke::RayQueryFeatures;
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

  // Each thing that takes a view off the path asked for, and the feature it has the shader hold
  struct Case {
    bool RayQueryScene::* field;
    RayQueryBlocker blocker;       // Why the G-buffer path is left, none when it is kept
    bool RayQueryFeatures::* feature; // Null for what the shader needs nothing extra for
  };

  constexpr std::array<Case, 9> cases {{
    { &RayQueryScene::volumeSurfaces, RayQueryBlocker::none, &RayQueryFeatures::volume },
    { &RayQueryScene::manyLights, RayQueryBlocker::none, &RayQueryFeatures::manyLights },
    { &RayQueryScene::twoSidedObjects, RayQueryBlocker::none, &RayQueryFeatures::twoSided },
    { &RayQueryScene::alphaCutouts, RayQueryBlocker::none, &RayQueryFeatures::alphaCutouts },
    { &RayQueryScene::refraction, RayQueryBlocker::refraction, &RayQueryFeatures::glass },
    { &RayQueryScene::foliage, RayQueryBlocker::foliage, &RayQueryFeatures::foliage },
    { &RayQueryScene::forwardObjects, RayQueryBlocker::forwardObject, nullptr },
    { &RayQueryScene::mirroredObjects, RayQueryBlocker::mirroredObject, nullptr },
    { &RayQueryScene::reflectivityOutOfRange, RayQueryBlocker::reflectivityRange, nullptr }
  }};

  void checkChoice()
  {
    using vke::chooseRayTracedPath;

    for (const RayTracedPath requested : { RayTracedPath::rayQueryGBuffer, RayTracedPath::rayQueryPrimary })
    {
      const auto plain = chooseRayTracedPath(requested, {});

      check(plain.path == requested && plain.blocker == RayQueryBlocker::none, "a plain scene takes what is asked");
      check(plain.features.bits() == 0, "a plain scene's shader holds nothing extra");

      for (const Case& entry : cases)
      {
        RayQueryScene scene;
        scene.*entry.field = true;

        const bool moves = entry.blocker != RayQueryBlocker::none && requested == RayTracedPath::rayQueryGBuffer;
        const auto choice = chooseRayTracedPath(requested, scene);

        check(choice.path == (moves ? RayTracedPath::rayQueryPrimary : requested), "the path a scene allows");
        check(choice.blocker == (moves ? entry.blocker : RayQueryBlocker::none), "the reason given");

        RayQueryFeatures expected;
        if (entry.feature)
        {
          expected.*entry.feature = true;
        }
        check(choice.features == expected, "the shader holds what the scene has");

        scene.cloud = true;
        const auto cloudy = chooseRayTracedPath(requested, scene);
        check(cloudy.path == RayTracedPath::pipeline && cloudy.blocker == RayQueryBlocker::cloud,
              "a cloud keeps the pipeline, whatever else the view holds");
      }
    }

    const auto off = chooseRayTracedPath(RayTracedPath::pipeline, {});

    check(off.path == RayTracedPath::pipeline && off.blocker == RayQueryBlocker::switchedOff, "switched off");
  }

  // The feature bits are the shader's specialization constant ids
  void checkFeatureBits()
  {
    check(RayQueryFeatures { .glass = true }.bits() == 1u, "glass is constant 0");
    check(RayQueryFeatures { .foliage = true }.bits() == 2u, "foliage is constant 1");
    check(RayQueryFeatures { .volume = true }.bits() == 4u, "volume is constant 2");
    check(RayQueryFeatures { .manyLights = true }.bits() == 8u, "many lights is constant 3");
    check(RayQueryFeatures { .twoSided = true }.bits() == 16u, "two-sided is constant 4");
    check(RayQueryFeatures { .alphaCutouts = true }.bits() == 32u, "alpha cutouts is constant 5");
    check(RayQueryFeatures { .maskedLights = true }.bits() == 64u, "masked lights is constant 6");
  }

  void checkReachableFeatures()
  {
    using vke::reachableRayQueryFeatures;

    const RayQueryFeatures own { .foliage = true, .manyLights = true };
    check(reachableRayQueryFeatures(own, true, true, true, true, false) == own, "views told apart hold only their own");
    check(reachableRayQueryFeatures(own, false, false, false, false, false) == own, "nothing traced adds nothing");

    const auto shared = reachableRayQueryFeatures(own, false, true, true, true, false);
    check(shared == RayQueryFeatures { .glass = true, .foliage = true, .volume = true, .manyLights = true,
                                       .twoSided = true },
          "views sharing a class hold every traced glass, volume surface and two-sided object");

    check(reachableRayQueryFeatures(own, true, false, false, false, true).maskedLights,
          "a view with a light left out holds the view test");
  }

  void checkDescriptions()
  {
    const std::string_view cloud = vke::describeRayTracedChoice({ RayTracedPath::pipeline, RayQueryBlocker::cloud });
    const std::string_view gbuffer = vke::describeRayTracedChoice({ RayTracedPath::rayQueryGBuffer });
    const std::string_view primary = vke::describeRayTracedChoice({ RayTracedPath::rayQueryPrimary });

    const std::string_view glass = vke::describeRayTracedChoice({ RayTracedPath::rayQueryPrimary,
                                                                  RayQueryBlocker::refraction });

    check(cloud.find("cloud") != std::string_view::npos, "a fallback names its reason");
    check(glass.find("refractive") != std::string_view::npos && glass.find("ray queries") != std::string_view::npos,
          "leaving the G-buffer names its reason");
    check(gbuffer.find("G-buffer") != std::string_view::npos, "the G-buffer path is named");
    check(primary.find("ray queries") != std::string_view::npos && primary != gbuffer, "the primary path is named");
  }

} // namespace

int main()
{
  checkRequest();
  checkChoice();
  checkFeatureBits();
  checkReachableFeatures();
  checkDescriptions();

  std::cout << (g_checks - g_failures) << '/' << g_checks << " checks passed\n";

  return g_failures == 0 ? 0 : 1;
}
