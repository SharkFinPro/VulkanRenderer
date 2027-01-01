// Headless checks of which level of detail an object is drawn at (LodSelection.h) and of how its error reaches the traced
// views' shading (ObjectFlags.h, LodError.glsl), and in SlotLevels.cpp of how the table's slots are chosen on workers
// (SlotLevels.h). No engine, no GPU: ctest runs this.
#include "source/components/renderingManager/LevelOfDetail.h"
#include "source/components/renderingManager/renderer3D/ObjectFlags.h"
#include "source/utilities/LodSelection.h"
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/packing.hpp>
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <string>

// SlotLevels.cpp
void checkSlotLevels(void (*check)(bool, const std::string&));

namespace shader {

  using namespace glm;

#include "LodError.glsl"

} // namespace shader

namespace {

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const std::string& name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  constexpr float infinity = std::numeric_limits<float>::infinity();
  constexpr float nan = std::numeric_limits<float>::quiet_NaN();

  // Levels with errors of 0.01, 0.02 and 0.04 of a model unit
  constexpr std::array<float, 3> errorsSquared { 0.0001f, 0.0004f, 0.0016f };

  // One unit covers 500 pixels at distance 1
  vke::LodCamera camera(const float pixelError = 1.0f)
  {
    glm::mat4 projection = glm::perspective(glm::radians(90.0f), 1.6f, 0.1f, 1000.0f);
    projection[1][1] *= -1.0f;

    return vke::makeLodCamera(glm::vec3(0.0f), projection, 1000.0f, pixelError);
  }

  // A box whose nearest point is at that distance
  vke::AABB boxAt(const float distance)
  {
    return { .min = { -1.0f, -1.0f, distance }, .max = { 1.0f, 1.0f, distance + 2.0f } };
  }

  uint32_t levelAt(const float distance,
                   const float pixelError = 1.0f)
  {
    return vke::coarsestLod(errorsSquared, vke::allowedLodErrorSquared(camera(pixelError), boxAt(distance)));
  }

  void checkThresholds()
  {
    // An error of 0.01 covers one pixel at a distance of 5
    check(levelAt(4.9f) == 0 && levelAt(5.1f) == 1, "the first level starts where its error is a pixel");
    check(levelAt(9.9f) == 1 && levelAt(10.1f) == 2, "so does the second");
    check(levelAt(19.9f) == 2 && levelAt(20.1f) == 3 && levelAt(1.0e6f) == 3, "and the last, which goes on for ever");
    check(levelAt(5.1f, 0.5f) == 0 && levelAt(1.3f, 4.0f) == 1, "the pixel error moves the distances");
    check(levelAt(1.3f, 1.0f) == 0, "a larger one makes objects coarser sooner");
  }

  void checkBounds()
  {
    check(vke::allowedLodErrorSquared(camera(), boxAt(-1.0f)) == 0.0f, "a camera inside the bounds allows no error");
    check(vke::coarsestLod(errorsSquared, 0.0f) == 0, "which is the model itself");

    constexpr std::array<float, 1> exact { 0.0f };
    check(vke::coarsestLod(exact, 0.0f) == 0, "even with a level that has no error");

    const vke::AABB diagonal { .min = { 3.0f, 4.0f, 0.0f }, .max = { 5.0f, 6.0f, 1.0f } };
    check(std::abs(vke::allowedLodErrorSquared(camera(), diagonal) - 0.0001f) < 1.0e-6f,
          "the distance is to the nearest point of the bounds");
  }

  void checkOrthographic()
  {
    // 100 pixels to the unit, however far
    const glm::mat4 projection = glm::ortho(-5.0f, 5.0f, -5.0f, 5.0f, 0.1f, 100.0f);
    const vke::LodCamera near = vke::makeLodCamera(glm::vec3(0.0f), projection, 1000.0f, 1.5f);

    check(vke::coarsestLod(errorsSquared, vke::allowedLodErrorSquared(near, boxAt(1.0f))) == 1 &&
          vke::coarsestLod(errorsSquared, vke::allowedLodErrorSquared(near, boxAt(90.0f))) == 1 &&
          vke::coarsestLod(errorsSquared, vke::allowedLodErrorSquared(near, boxAt(-1.0f))) == 1,
          "an orthographic view's level does not depend on the distance");
  }

  void checkScale()
  {
    const glm::mat4 stretched = glm::scale(glm::rotate(glm::mat4(1.0f), 1.0f, glm::vec3(1.0f, 2.0f, 3.0f)),
                                           glm::vec3(0.5f, -4.0f, 2.0f));

    check(std::abs(vke::largestScaleSquared(stretched) - 16.0f) < 1.0e-4f, "the largest scale counts, mirrored or not");

    // Four times as large, so the error of 0.01 covers a pixel four times as far away
    const auto levelOf = [&](const float distance) {
      vke::LodState state;
      state.allow(vke::allowedLodErrorSquared(camera(), boxAt(distance)), 1);
      return state.select(errorsSquared, vke::largestScaleSquared(stretched), 0);
    };

    check(levelOf(19.0f) == 0 && levelOf(21.0f) == 1, "the scale moves the distances");

    vke::LodState flat;
    flat.allow(1.0f, 1);
    check(flat.select(errorsSquared, 0.0f, 0) == 0, "a model scaled to nothing is drawn whole");
  }

  void checkNonFinite()
  {
    check(vke::coarsestLod(errorsSquared, nan) == 0 && vke::coarsestLod(errorsSquared, infinity) == 0,
          "an allowed error that is not finite allows none");

    const glm::mat4 projection = glm::perspective(1.0f, 1.0f, 0.1f, 100.0f);
    const vke::LodCamera empty = vke::makeLodCamera(glm::vec3(0.0f), projection, 0.0f, 1.0f);
    check(vke::coarsestLod(errorsSquared, vke::allowedLodErrorSquared(empty, boxAt(5.0f))) == 0 &&
          vke::coarsestLod(errorsSquared, vke::allowedLodErrorSquared(empty, boxAt(-1.0f))) == 0,
          "a view without area draws the model itself");

    for (const float value : { nan, infinity })
    {
      vke::LodState state;
      state.allow(1.0f, 1);
      state.allow(value, 1);
      state.allow(1.0f, 1);
      check(state.select(errorsSquared, 1.0f, 0) == 0, "one that is not finite wins over the others of its frame");
    }

    vke::LodState scaled;
    scaled.allow(1.0f, 1);
    check(scaled.select(errorsSquared, nan, 0) == 0, "a scale that is not a number draws the model itself");
  }

  uint32_t step(vke::LodState& state,
                const float distance,
                const uint64_t frame)
  {
    state.allow(vke::allowedLodErrorSquared(camera(), boxAt(distance)), frame);

    return state.select(errorsSquared, 1.0f, 0);
  }

  void checkHysteresis()
  {
    vke::LodState state;
    uint64_t frame = 0;

    check(step(state, 5.1f, ++frame) == 1, "an object's first frame takes the coarsest level allowed");
    check(step(state, 4.9f, ++frame) == 0, "a finer level is taken at once");
    check(step(state, 5.1f, ++frame) == 0 && step(state, 5.9f, ++frame) == 0, "a coarser one waits");
    check(step(state, 6.1f, ++frame) == 1, "until its error is well below the limit");
    check(step(state, 5.1f, ++frame) == 1, "and is then kept down to the limit");
    check(step(state, 100.0f, ++frame) == 3 && step(state, 1.0f, ++frame) == 0, "a jump goes all the way");

    // Hovering at a boundary
    vke::LodState hovering;
    uint32_t switches = 0;
    uint32_t previous = step(hovering, 10.0f, ++frame);

    for (int i = 0; i < 100; ++i)
    {
      const uint32_t level = step(hovering, i % 2 == 0 ? 9.8f : 10.2f, ++frame);
      switches += level != previous ? 1u : 0u;
      previous = level;
    }

    check(switches <= 1, "an object that hovers at a boundary stays at one level");

    check(step(state, 4.0f, ++frame) == 0 && step(state, 5.1f, frame + 2) == 1,
          "a level older than a frame does not count");
  }

  void checkSharedState()
  {
    vke::LodState state;
    state.allow(1.0f, 7);
    state.allow(0.0002f, 7);
    state.allow(1.0f, 7);

    check(state.select(errorsSquared, 1.0f, 0) == 1, "the submission that needs the finest level decides");
    check(state.select(errorsSquared, 1.0f, 0) == 1 && state.select({}, 1.0f, 3) == 1,
          "every submission of a frame gets the same level");
  }

  void checkCap()
  {
    const auto levelWith = [](const float distance, const uint32_t finest) {
      vke::LodState state;
      state.allow(vke::allowedLodErrorSquared(camera(), boxAt(distance)), 1);
      return state.select(errorsSquared, 1.0f, finest);
    };

    check(levelWith(1.0f, 2) == 2, "an object near by is no finer than the finest level");
    check(levelWith(1000.0f, 2) == 3, "one far away is as coarse as without it");
    check(levelWith(1.0f, 9) == 3, "a model without that level is drawn at its coarsest");

    check(levelWith(-1.0f, 2) == 2, "nor is one the camera is inside of");

    vke::LodState none;
    none.allow(1.0f, 1);
    check(none.select({}, 1.0f, 9) == 0, "and one without levels whole");
  }

  // What must be the model itself stays so whatever the finest level
  void checkWhole()
  {
    vke::LodState state;
    state.allow(1.0f, 1);
    state.requireWhole(1);
    state.allow(1.0f, 1);
    check(state.select(errorsSquared, 1.0f, 2) == 0, "a draw that needs the model itself gets it despite a finest level");
    check(state.select(errorsSquared, 1.0f, 2) == 0, "and so do the object's other draws of the frame");

    state.allow(1.0f, 2);
    check(state.select(errorsSquared, 1.0f, 2) == 3, "a later frame without such a draw does not");

    for (const float value : { nan, infinity })
    {
      vke::LodState allowed;
      allowed.allow(1.0f, 1);
      allowed.allow(value, 1);
      check(allowed.select(errorsSquared, 1.0f, 2) == 0, "an error that is not finite draws the model itself despite it");

      vke::LodState scaled;
      scaled.allow(1.0f, 1);
      check(scaled.select(errorsSquared, value == infinity ? 0.0f : value, 2) == 0, "so does a scale of nothing or none");
    }
  }

  // A far view that draws the object and a near one that does not, as a map in a corner and the main view
  void checkViews()
  {
    std::array<vke::LodCamera, 2> cameras { camera(), camera() };
    cameras[0].position.z = -1000.0f;

    const vke::AABB box = boxAt(8.0f);
    const auto level = [&](const bool castsShadows, const uint32_t drawing) {
      return vke::coarsestLod(errorsSquared, vke::allowedLodErrorSquared(cameras, box, castsShadows,
        [drawing](const size_t view) { return (drawing >> view & 1u) != 0; }));
    };

    check(level(false, 0b01) == 3 && level(false, 0b10) == 1, "the view that draws an object decides its level");
    check(level(false, 0b11) == 1, "of several, the one that needs the finest");
    check(level(true, 0b01) == 1, "a shadow caster is also as fine as a view its shadow alone reaches needs");
    check(level(true, 0b00) == 1, "even when no view draws it");

    vke::LodState unseen;
    unseen.allow(vke::allowedLodErrorSquared(cameras, box, false, [](size_t) { return false; }), 1);
    check(unseen.select(errorsSquared, 1.0f, 0) == 3, "an outline no view draws asks for nothing");

    cameras[0].allowedErrorSquared = infinity;
    vke::LodState state;
    state.allow(vke::allowedLodErrorSquared(cameras, box, false, [](size_t) { return true; }), 1);
    check(state.select(errorsSquared, 1.0f, 2) == 0, "a view without area among others draws the model itself");
  }

  void checkSettings()
  {
    check(vke::LevelOfDetail {}.isEnabled(), "levels are on by default");

    for (const float off : { 0.0f, -1.0f, nan, infinity })
    {
      check(!vke::LevelOfDetail { .pixelError = off }.isEnabled(), "zero and senseless pixel errors turn them off");
    }
  }

  std::string readShader(const std::string& name)
  {
    std::ifstream file(std::string(VKE_SHADER_DIR) + "/" + name);

    return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
  }

  void checkErrorBits()
  {
    check(vke::objectLodErrorBits(0.0f) == 0 && vke::objectLodErrorBits(nan) == 0, "no error sets no bits");

    bool above = true;
    bool close = true;
    bool apart = true;

    for (float error = 1.0e-6f; error < 60000.0f; error *= 1.37f)
    {
      const uint32_t bits = vke::objectLodErrorBits(error);
      const float unpacked = glm::unpackHalf2x16(bits).y;

      above = above && unpacked >= error;
      close = close && unpacked <= error * 1.01f + 1.0e-6f;
      apart = apart && (bits & 0xffffu) == 0;
    }

    check(above && close, "the object table's error is the level's, rounded up");
    check(apart, "it leaves the object's other flags alone");
    check(std::isfinite(glm::unpackHalf2x16(vke::objectLodErrorBits(infinity)).y), "and is finite whatever the error");
    check(readShader("common/SceneData.glsl").find("unpackHalf2x16(objects[object].flags).y") != std::string::npos,
          "SceneData.glsl reads it from there");
  }

  void checkErrorAlpha()
  {
    check(shader::encodeLodError(0.0f) == 1.0f && shader::decodeLodError(1.0f) == 0.0f,
          "the model itself has the alpha of any surface");
    check(shader::encodeLodError(nan) == 1.0f, "so does an error that is not a number");

    bool covered = true;
    bool close = true;
    bool marked = true;

    // From a hundredth of a pixel to a quarter of the view
    for (float error = 1.0e-5f; error < 0.25f; error *= 1.21f)
    {
      const float alpha = shader::encodeLodError(error);
      const float stored = std::round(alpha * 255.0f) / 255.0f;
      const float decoded = shader::decodeLodError(stored);

      covered = covered && decoded >= error * 0.9999f;
      close = close && (decoded <= error * 1.4143f || decoded < 0.0001f);
      marked = marked && stored > 0.9f && stored < 1.0f;
    }

    check(covered, "an 8 bit alpha holds no less than the error");
    check(close, "and at most a step more");
    check(marked, "no error looks like a volume surface or an empty pixel");
    check(shader::encodeLodError(infinity) > 0.9f, "nor does one past the last step");

    const std::string shading = readShader("rayTracing/RayQueryShading.glsl");

    check(shading.find("albedo.a < 0.9)") != std::string::npos,
          "RayQueryShading.glsl tells volume surfaces by that alpha");
    check(shading.find("surface.shadowOrigin += surface.normal * lift;") != std::string::npos &&
          shading.find("rayOrigin = surface.position + surface.normal * lift;") != std::string::npos,
          "and starts the shadow rays and the reflected ray the error off the surface");
  }

} // namespace

int main()
{
  checkThresholds();
  checkBounds();
  checkOrthographic();
  checkScale();
  checkNonFinite();
  checkHysteresis();
  checkSharedState();
  checkCap();
  checkWhole();
  checkViews();
  checkSettings();
  checkErrorBits();
  checkErrorAlpha();
  checkSlotLevels(check);

  if (g_failures > 0)
  {
    std::cout << g_failures << " of " << g_checks << " checks failed\n";
    return EXIT_FAILURE;
  }

  std::cout << g_checks << " checks passed\n";
  return EXIT_SUCCESS;
}
