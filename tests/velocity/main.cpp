// Headless checks of the velocity buffer: the convention and the camera-motion reconstruction (Velocity.h, mirrored by
// shaders/common/Velocity.glsl), the previous-transform bookkeeping (TransformHistory.h, MotionHistory), the settings
// rules, and the shader blocks the C++ side mirrors. No engine, no GPU: ctest runs this.
#include "components/renderingManager/PostProcess.h"
#include "components/renderingManager/Velocity.h"
#include "components/renderingManager/renderer3D/Renderer3DPushConstants.h"
#include "components/renderingManager/renderer3D/foliage/Swordfern.h"
#include "utilities/SkinHistory.h"
#include "utilities/TransformHistory.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>
#include <array>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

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

  bool nearly(const glm::vec2& a,
              const glm::vec2& b,
              const float tolerance = 1e-4f)
  {
    return glm::length(a - b) <= tolerance;
  }

  bool nearly(const float a,
              const float b,
              const float tolerance = 1e-5f)
  {
    return std::fabs(a - b) <= tolerance;
  }

  // The engine's projection: Vulkan's 0..1 depth, y flipped (RenderInfo::getProjectionMatrix)
  glm::mat4 projection(const float aspect = 16.0f / 9.0f)
  {
    glm::mat4 result = glm::perspective(glm::radians(60.0f), aspect, 0.1f, 100.0f);
    result[1][1] *= -1.0f;

    return result;
  }

  glm::mat4 viewProjectionAt(const glm::vec3& eye,
                             const glm::vec3& target = glm::vec3(0.0f, 0.0f, -10.0f))
  {
    return projection() * glm::lookAt(eye, target, glm::vec3(0.0f, 1.0f, 0.0f));
  }

  glm::vec4 clipOf(const glm::mat4& viewProjection,
                   const glm::vec3& world)
  {
    return viewProjection * glm::vec4(world, 1.0f);
  }

  // The pixel a world point lands on and the depth it holds, from its clip position
  struct Pixel {
    glm::vec2 uv;
    float depth;
  };

  Pixel pixelOf(const glm::mat4& viewProjection,
                const glm::vec3& world)
  {
    const glm::vec4 clip = clipOf(viewProjection, world);

    return { vke::clipToUv(clip), clip.z / clip.w };
  }

  void testStaticCamera()
  {
    const glm::mat4 viewProjection = viewProjectionAt(glm::vec3(1.0f, 2.0f, 3.0f));

    for (const glm::vec3& point : { glm::vec3(0.0f, 0.0f, -10.0f), glm::vec3(2.0f, 1.0f, -5.0f), glm::vec3(-3.0f, 0.5f, -20.0f) })
    {
      const glm::vec4 clip = clipOf(viewProjection, point);

      check(nearly(vke::velocityFromClip(clip, clip), glm::vec2(0.0f), 1e-7f), "a static point has no velocity");

      const Pixel pixel = pixelOf(viewProjection, point);

      check(nearly(vke::cameraVelocity(pixel.uv, pixel.depth, glm::inverse(viewProjection), viewProjection),
                   glm::vec2(0.0f), 1e-4f),
            "a static camera has no camera velocity at any depth");
    }
  }

  void testPureTranslation()
  {
    // A point straight ahead of the camera at distance d, the camera moving right by t: the point slides left across
    // the image by t / (2 d tan(fov / 2) aspect) of its width, which is a negative change in u
    constexpr float distance = 10.0f;
    constexpr float step = 0.5f;
    const float aspect = 16.0f / 9.0f;
    const glm::mat4 previous = projection(aspect) * glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::mat4 current = projection(aspect) * glm::lookAt(glm::vec3(step, 0.0f, 0.0f), glm::vec3(step, 0.0f, -1.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::vec3 world(0.0f, 0.0f, -distance);

    const Pixel pixel = pixelOf(current, world);
    const glm::vec2 velocity = vke::velocityFromClip(clipOf(current, world), clipOf(previous, world));

    const float expectedU = -step / (2.0f * distance * std::tan(glm::radians(30.0f)) * aspect);

    check(nearly(velocity.x, expectedU, 1e-6f) && nearly(velocity.y, 0.0f, 1e-6f),
          "a camera moving right moves a point ahead left by step over the view width at its depth");

    check(nearly(vke::cameraVelocity(pixel.uv, pixel.depth, glm::inverse(current), previous), velocity, 1e-4f),
          "the reconstruction from depth gives the same translation velocity");

    const glm::vec3 farther(0.0f, 0.0f, -2.0f * distance);
    const glm::vec2 fartherVelocity = vke::velocityFromClip(clipOf(current, farther), clipOf(previous, farther));

    check(nearly(fartherVelocity.x, expectedU * 0.5f, 1e-6f), "twice as far moves half as much (parallax)");
  }

  void testRoundTrip()
  {
    const glm::mat4 previous = viewProjectionAt(glm::vec3(0.0f, 1.0f, 4.0f));
    const glm::mat4 current = viewProjectionAt(glm::vec3(0.6f, 1.2f, 3.5f), glm::vec3(0.4f, 0.0f, -10.0f));
    const glm::mat4 inverse = glm::inverse(current);

    const std::array points { glm::vec3(0.0f, 0.0f, -10.0f), glm::vec3(3.0f, -1.0f, -6.0f), glm::vec3(-4.0f, 2.0f, -15.0f) };
    bool matchesProjection = true;
    bool matchesReconstruction = true;

    for (const glm::vec3& point : points)
    {
      const glm::vec2 viaUv = pixelOf(current, point).uv - pixelOf(previous, point).uv;
      const glm::vec2 viaClip = vke::velocityFromClip(clipOf(current, point), clipOf(previous, point));
      const Pixel pixel = pixelOf(current, point);

      matchesProjection = matchesProjection && nearly(viaUv, viaClip, 1e-6f);
      matchesReconstruction = matchesReconstruction
        && nearly(vke::cameraVelocity(pixel.uv, pixel.depth, inverse, previous), viaUv, 2e-4f);
    }

    check(matchesProjection, "the velocity is the difference of the two projected UVs");
    check(matchesReconstruction, "the camera-only reconstruction from depth is the difference of the two projected UVs");
  }

  // At depth 1 (the far plane, where the prepass leaves background) a pure rotation moves the center pixel by the
  // tangent of the angle over the view width at unit distance, whatever the far plane's distance
  void testCameraVelocityAtDepthOneUnderRotation()
  {
    constexpr float angle = 0.05f;
    const float aspect = 16.0f / 9.0f;
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    const glm::mat4 previous = projection(aspect) * glm::lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f), up);
    const glm::mat4 current = projection(aspect)
      * glm::lookAt(glm::vec3(0.0f), glm::vec3(std::sin(angle), 0.0f, -std::cos(angle)), up);

    const glm::vec2 velocity = vke::cameraVelocity(glm::vec2(0.5f), 1.0f, glm::inverse(current), previous);
    const float expectedU = -std::tan(angle) / (2.0f * std::tan(glm::radians(30.0f)) * aspect);

    check(nearly(velocity.x, expectedU, 1e-4f) && nearly(velocity.y, 0.0f, 1e-4f),
          "a camera yawing right moves the center pixel at depth 1 left by tan(angle) over the view width");

    check(nearly(vke::cameraVelocity(glm::vec2(0.5f), 1.0f, glm::inverse(previous), previous), glm::vec2(0.0f), 1e-6f),
          "no rotation gives no camera velocity at depth 1");
  }

  void testBehindThePreviousCamera()
  {
    const glm::vec4 current(0.2f, 0.1f, 0.5f, 1.0f);

    check(nearly(vke::velocityFromClip(current, glm::vec4(0.0f, 0.0f, 0.0f, 0.0f)), glm::vec2(0.0f), 0.0f),
          "a previous position on the camera plane gives no motion");
    check(nearly(vke::velocityFromClip(current, glm::vec4(3.0f, 1.0f, -1.0f, -2.0f)), glm::vec2(0.0f), 0.0f),
          "a previous position behind the camera gives no motion");
    check(nearly(vke::velocityFromClip(glm::vec4(0.2f, 0.1f, 0.5f, -1.0f), glm::vec4(0.2f, 0.1f, 0.5f, 1.0f)),
                 glm::vec2(0.0f), 0.0f),
          "a current position behind the camera gives no motion");
  }

  bool finiteAndWithin(const glm::vec2& value,
                       const float limit)
  {
    return std::isfinite(value.x) && std::isfinite(value.y)
      && std::fabs(value.x) <= limit && std::fabs(value.y) <= limit;
  }

  void testClampAndNearZeroW()
  {
    const glm::vec4 current(0.2f, 0.1f, 0.5f, 1.0f);

    // A previous position barely in front of the camera plane lands a huge distance away
    for (const float w : { 2e-6f, 1e-5f, 1e-3f })
    {
      const glm::vec2 velocity = vke::velocityFromClip(current, glm::vec4(1.0f, -1.0f, 0.5f, w));

      check(finiteAndWithin(velocity, vke::s_velocityMaxUv),
            "a previous w near zero gives a finite velocity within the clamp");
    }

    check(nearly(vke::velocityFromClip(current, glm::vec4(1.0f, -1.0f, 0.5f, 1e-5f)),
                 glm::vec2(-vke::s_velocityMaxUv, vke::s_velocityMaxUv), 0.0f),
          "a velocity beyond the limit is clamped per component to it");

    check(nearly(vke::velocityFromClip(current, glm::vec4(0.25f, 0.2f, 0.5f, 1.0f)), glm::vec2(-0.025f, -0.05f), 1e-6f),
          "a velocity within the limit is unchanged");

    check(nearly(vke::velocityFromClip(current, glm::vec4(1.0f, -1.0f, 0.5f, 0.0f)), glm::vec2(0.0f), 0.0f),
          "a previous w of zero gives no motion");

    const float notANumber = std::nanf("");

    check(nearly(vke::velocityFromClip(current, glm::vec4(1.0f, -1.0f, 0.5f, notANumber)), glm::vec2(0.0f), 0.0f),
          "a previous w that is not a number gives no motion");

    // A reconstruction whose world position is at infinity (w = 0) has no reliable motion either
    check(nearly(vke::cameraVelocity(glm::vec2(0.5f), 1.0f, glm::mat4(0.0f), glm::mat4(1.0f)), glm::vec2(0.0f), 0.0f),
          "a world position with w of zero gives no camera velocity");
  }

  struct Submission {
    glm::mat4 model;
    uint64_t frame;
    glm::mat4 expectedPrevious;
    const char* name;
  };

  void testTransformHistory()
  {
    const glm::mat4 a = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    const glm::mat4 b = glm::translate(glm::mat4(1.0f), glm::vec3(2.0f, 0.0f, 0.0f));
    const glm::mat4 c = glm::translate(glm::mat4(1.0f), glm::vec3(3.0f, 0.0f, 0.0f));

    vke::TransformHistory history;

    // The first submission of a frame is the one the next frame's previous comes from
    const std::array submissions {
      Submission { a, 1, a, "the first submission has no previous and uses its own matrix" },
      Submission { a, 1, a, "a second submission in the same frame with the same matrix keeps the previous" },
      Submission { b, 2, a, "the next frame's previous is the last frame's matrix" },
      Submission { b, 2, a, "a repeat in that frame with the same matrix keeps its previous" },
      Submission { c, 2, c, "a second submission in the same frame with a different matrix has no history of its own" },
      Submission { b, 2, a, "a submission with the first matrix still keeps its previous after one that differs" },
      Submission { c, 3, b, "the next frame after a two-matrix frame takes the first submission's matrix as previous" },
      Submission { a, 7, a, "an object missing for several frames starts over rather than streaking" }
    };

    for (const Submission& submission : submissions)
    {
      check(history.advance(submission.model, submission.frame) == submission.expectedPrevious, submission.name);
    }

    vke::TransformHistory other;

    check(other.advance(c, 1) == c && other.advance(a, 2) == c, "histories are independent per object");
  }

  void testTransformRest()
  {
    const glm::mat4 a = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    const glm::mat4 b = glm::translate(glm::mat4(1.0f), glm::vec3(2.0f, 0.0f, 0.0f));

    vke::TransformHistory history;

    check(!history.rest(1), "an object never submitted cannot rest");
    static_cast<void>(history.advance(a, 1));
    check(history.rest(1) && history.rest(2) && history.rest(3) && history.frame == 3,
          "a new object rests in its frame and in each one that follows");
    check(!history.rest(5) && history.frame == 3, "a gap is left to advance");
    check(history.advance(b, 4) == a, "a move after resting has the matrix rested with as previous");
    check(!history.rest(4) && !history.rest(5) && history.frame == 4, "an object that just moved cannot rest");
    check(history.advance(b, 5) == b && history.rest(6), "it rests once its previous matrix caught up");
    static_cast<void>(history.advance(a, 6));
    check(!history.rest(6) && !history.rest(7), "an object given a second matrix in a frame cannot rest");
    check(history.advance(a, 7) == b, "the next frame's previous is the first matrix");
  }

  void testMotionHistory()
  {
    const glm::mat4 first = viewProjectionAt(glm::vec3(0.0f, 0.0f, 4.0f));
    const glm::mat4 second = viewProjectionAt(glm::vec3(1.0f, 0.0f, 4.0f));

    vke::MotionHistory history;

    check(!history.hasPrevious(), "a new history has no previous");
    check(history.advance(first) == first && history.hasPrevious(), "the first advance returns the current matrix");
    check(history.advance(second) == first, "the next advance returns the last frame's matrix");

    history.reset();

    check(!history.hasPrevious() && history.advance(first) == first, "a reset starts over with the current matrix");
  }

  void testSettings()
  {
    vke::PostProcessSettings settings;

    check(settings.debugView == vke::PostDebugView::none && !vke::velocityWanted(settings, vke::ViewShading::forward),
          "a view wants no velocity by default");

    settings.debugView = vke::PostDebugView::velocity;

    check(vke::velocityWanted(settings, vke::ViewShading::forward) && vke::isValidPostProcessSettings(settings),
          "the velocity debug view wants velocity and is valid");

    for (const vke::PostDebugView view : { vke::PostDebugView::lightTiles, vke::PostDebugView::lightTilesWalked })
    {
      settings.debugView = view;

      check(vke::velocityWanted(settings, vke::ViewShading::forward) && vke::isValidPostProcessSettings(settings),
            "a light tile debug view wants the depth and is valid");
    }

    settings.debugView = static_cast<vke::PostDebugView>(8);

    check(!vke::isValidPostProcessSettings(settings), "an unknown debug view is invalid");
  }

  std::string readFile(const char* path)
  {
    std::ifstream file(path);
    std::stringstream buffer;
    buffer << file.rdbuf();

    return buffer.str();
  }

  std::string constantValue(const std::string& text,
                            const std::string& name)
  {
    const std::regex pattern("\\b" + name + "\\s*=\\s*([-0-9.e]+)");
    std::smatch match;

    return std::regex_search(text, match, pattern) ? match[1].str() : std::string {};
  }

  // The field names of the first block whose head matches, in order
  std::vector<std::string> blockFields(const std::string& text,
                                       const std::string& head)
  {
    std::smatch block;

    if (!std::regex_search(text, block, std::regex(head + "\\s*\\{([^}]*)\\}")))
    {
      return {};
    }

    const std::string body = block[1].str();
    const std::regex field("\\b(?:float|uint|int|mat4|SwordfernParams)\\s+(\\w+)\\s*;");
    std::vector<std::string> names;

    for (std::sregex_iterator it(body.begin(), body.end(), field), end; it != end; ++it)
    {
      names.push_back((*it)[1].str());
    }

    return names;
  }

  const std::string pushBlockHead = R"(layout\(push_constant\)\s+uniform\s+\w+)";

  void testShaderConvention()
  {
    const std::string glsl = readFile(VKE_VELOCITY_GLSL);

    check(!glsl.empty(), "Velocity.glsl is readable");
    check(!constantValue(glsl, "VELOCITY_MAX_UV").empty()
          && nearly(std::stof(constantValue(glsl, "VELOCITY_MAX_UV")), vke::s_velocityMaxUv, 1e-12f),
          "VELOCITY_MAX_UV matches s_velocityMaxUv");
    check(!constantValue(glsl, "VELOCITY_MIN_CLIP_W").empty()
          && nearly(std::stof(constantValue(glsl, "VELOCITY_MIN_CLIP_W")), vke::s_velocityMinClipW, 1e-12f),
          "VELOCITY_MIN_CLIP_W matches s_velocityMinClipW");
    check(glsl.find("clip.xy / clip.w * 0.5 + 0.5") != std::string::npos
          && glsl.find("current) - clipToUv(previous") != std::string::npos,
          "Velocity.glsl writes current minus previous UV from clip xy / w * 0.5 + 0.5");

    const std::string data = readFile(VKE_VELOCITY_DATA_GLSL);

    check(data.find("set = 2, binding = 0") != std::string::npos && data.find("set = 2, binding = 1") != std::string::npos,
          "the velocity set is set 2, previous models at binding 0 and the cameras at 1");
    check((blockFields(data, R"(uniform\s+VelocityCamera)") == std::vector<std::string> { "viewProjection", "previousViewProjection" }),
          "VelocityData.glsl's camera block is the current then the previous view-projection");
  }

  void testPushBlocks()
  {
    const std::string debug = readFile(VKE_VELOCITY_DEBUG_FRAG);

    check(!debug.empty() && blockFields(debug, pushBlockHead) == std::vector<std::string> { "fullScalePixels" }
          && sizeof(vke::VelocityDebugPush) == 4,
          "VelocityDebug.frag's push block matches VelocityDebugPush");

    const std::string fern = readFile(VKE_VELOCITY_SWORDFERN_VERT);

    check(!fern.empty() && blockFields(fern, pushBlockHead) == std::vector<std::string> { "fern", "previousTime" }
          && offsetof(vke::swordfern::VelocityPushConstant, fern) == 0
          && offsetof(vke::swordfern::VelocityPushConstant, previousTime) == sizeof(vke::swordfern::PushConstant),
          "VelocitySwordfern.vert's push block is the fern's, then the previous time");

    const std::string curtain = readFile(VKE_CURTAIN_DISPLACEMENT_GLSL);

    check((blockFields(curtain, pushBlockHead) == std::vector<std::string> { "amplitude", "period", "shininess" })
          && offsetof(vke::CurtainPushConstant, amplitude) == 0 && offsetof(vke::CurtainPushConstant, period) == 4
          && offsetof(vke::CurtainPushConstant, shininess) == 8
          && offsetof(vke::BumpyCurtainPushConstant, shininess) == 8,
          "the curtain displacement reads the leading floats both curtain push constants share");
    check(readFile(VKE_VELOCITY_CURTAIN_VERT).find("curtainPosition(inPosition)") != std::string::npos,
          "VelocityCurtain.vert displaces with the shared function");
  }

  void testSkinHistory()
  {
    using enum vke::SkinHistory::Write;

    vke::SkinHistory skin;
    check(skin.draw(5, true) == still, "skin: first drawn, it did not move");
    check(skin.draw(5, true) == none, "skin: written once a frame");
    check(skin.draw(6, true) == none, "skin: nothing to write in the same pose");

    skin.changePose();
    check(skin.draw(7, true) == moved, "skin: a new pose in the next frame moves it");
    check(skin.draw(7, true) == none, "skin: moved once a frame");

    skin.changePose();
    check(skin.draw(8, true) == moved, "skin: another pose moves it again");
    check(skin.draw(9, true) == rest, "skin: where it stops, its motion is out of date");
    check(skin.draw(10, true) == none, "skin: which is said once");

    skin.changePose();
    check(skin.draw(12, true) == still, "skin: after a frame without it, it did not move");
    check(skin.draw(13, true) == none, "skin: nor has it a motion to take back");
  }

  // While nothing of it shows, a mesh may keep an older pose
  void testSkinWaiting()
  {
    using enum vke::SkinHistory::Write;

    vke::SkinHistory skin;
    check(!skin.canWait(), "waiting skin: not before it was ever written");
    check(skin.draw(1, true) == still && !skin.canWait(), "waiting skin: nor is there anything to wait with");

    skin.changePose();
    check(skin.canWait(), "waiting skin: with a new pose");

    skin.changePose();
    check(skin.canWait() && skin.draw(9, true) == still, "waiting skin: once it shows, it did not move");

    skin.changePose();
    check(skin.draw(10, true) == moved, "waiting skin: and then it does");
  }

  // Nothing is written for a velocity nobody reads, and none that is old is read later
  void testSkinWithoutVelocity()
  {
    using enum vke::SkinHistory::Write;

    vke::SkinHistory skin;
    check(skin.draw(1, false) == still, "unread skin: first drawn");

    skin.changePose();
    check(skin.draw(2, false) == moved, "unread skin: a new pose");
    check(skin.draw(3, false) == none && skin.draw(4, false) == none, "unread skin: free where it stops");
    check(skin.draw(5, true) == rest, "unread skin: once read, it is at rest");
    check(skin.draw(6, true) == none, "unread skin: which is said once");
  }

  // A coarser level of detail needs the first vertices alone
  void testPosedVertices()
  {
    using enum vke::SkinHistory::Write;
    const auto is = [](const vke::PosedVertices::Range range, const uint32_t count, const uint32_t moved) {
      return range.count == count && range.moved == moved;
    };

    vke::PosedVertices posed;
    check(is(posed.write(still, 40), 40, 0), "posed: first written");
    check(is(posed.write(moved, 40), 40, 40), "posed: all moved");
    check(is(posed.write(none, 10), 0, 0), "posed: a coarser level has them already");
    check(is(posed.write(moved, 10), 10, 10), "posed: and poses no more than it needs");
    check(is(posed.write(moved, 40), 40, 10), "posed: what a finer one adds says nothing of how far it moved");
    check(is(posed.write(moved, 10), 10, 10), "posed: coarser again");
    check(is(posed.write(none, 40), 40, 0), "posed: a finer one in the same pose");
    check(is(posed.write(none, 40), 0, 0), "posed: once");
    check(is(posed.write(moved, 10), 10, 10), "posed: coarser a last time");
    check(is(posed.write(rest, 40), 40, 0), "posed: a finer one where it stops");
  }

} // namespace

int main()
{
  testStaticCamera();
  testPureTranslation();
  testRoundTrip();
  testCameraVelocityAtDepthOneUnderRotation();
  testBehindThePreviousCamera();
  testClampAndNearZeroW();
  testTransformHistory();
  testTransformRest();
  testSkinHistory();
  testSkinWithoutVelocity();
  testSkinWaiting();
  testPosedVertices();
  testMotionHistory();
  testSettings();
  testShaderConvention();
  testPushBlocks();

  if (g_failures == 0)
  {
    std::cout << "velocity: " << g_checks << " checks passed\n";
    return 0;
  }

  std::cout << "velocity: " << g_failures << " of " << g_checks << " checks failed\n";
  return 1;
}
