// A rigged model of boxes on a floor: a body, an upper arm with a forearm, and an arm that a node of negative scale
// mirrors. The arms swing, and the sliders turn them further. Two more sliders blend the swing with a pose of raised
// arms, both of them or the upper arm's alone.
//
// --raster           draws without ray tracing
// --many             100 instances in a grid, each posed differently
// --script           swings by the frame number instead of the time
// --blend F          starts "Raise both arms" at F, 0 to 1
// --layer F          starts "Raise one arm" at F, 0 to 1
// --skin             draws the arms as skinned tubes instead of boxes
// --still N          stops posing after N frames; with 200 and --frames 400, the static shadow BLAS would take the parts
//                    in while frames are counted, were they not kept out of it
// --outline          outlines the rig (with --many, the one --pick aims at)
// --pick             puts the cursor, for the engine only, on the forearm and prints how often the rig was picked;
//                    fails when more than a few frames missed it
// --debug-view NAME  shows an internal image, such as velocity
// --forward          shades the view forward instead of deferred
// --frames N         runs N frames (at least 360), prints the draws, instances and static shadow BLAS
//                    builds and exits
#include "FrameReport.h"
#include "Sleeves.h"
#include "../common/gui.h"
#include "../common/shading.h"
#include "../common/testConfig.h"
#include <source/VulkanEngine.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/objects/RiggedModel.h>
#include <source/components/assets/objects/RiggedModelFile.h>
#include <source/components/assets/objects/RiggedObject.h>
#include <source/components/assets/objects/RigPose.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/lighting/LightingManager.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/pipelines/implementations/vertexInputs/Vertex.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/MousePicker.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#ifdef _MSC_VER
#include <crtdbg.h>
#endif

namespace {

  constexpr const char* s_rigPath = "assets/models/rig_swing.gltf";

  struct Options {
    vke::PostDebugView debugView = vke::PostDebugView::none;
    vke::ViewShading shading = vke::ViewShading::deferred;
    std::optional<uint32_t> still;
    uint32_t frames = 0;
    float blend = 0.0f;
    float layer = 0.0f;
    bool raster = false;
    bool many = false;
    bool skin = false;
    bool script = false;
    bool outline = false;
    bool pick = false;
  };

  struct Sliders {
    // Angles, in radians, added to the swing
    float shoulder = 0.0f;
    float elbow = 0.0f;
    float mirroredShoulder = 0.0f;
    // Weights of the raised pose, for both arms and then for the upper arm's
    float raiseBoth = 0.0f;
    float raiseOne = 0.0f;
  };

  struct Bones {
    size_t upperArm = 0;
    size_t forearm = 0;
    size_t mirroredArm = 0;
  };

  struct Scene {
    std::shared_ptr<vke::RiggedModel> model;
    std::vector<std::shared_ptr<vke::RiggedObject>> rigs;
    // The one --pick aims at and --outline outlines: in the front row, so that nothing hides it
    std::shared_ptr<vke::RiggedObject> subject;
    std::shared_ptr<vke::RenderObject> floor;
    std::array<std::shared_ptr<vke::Light>, 2> lights;
    Bones bones;
    std::vector<vke::BoneTransform> raised;
    // The bones of the upper arm and below
    std::vector<float> oneArm;
    // Reused by every rig's pose
    std::vector<vke::BoneTransform> local;
    std::vector<vke::BoneTransform> posed;
  };

  // Where --pick puts the cursor
  struct Cursor {
    float x = 0.0f;
    float y = 0.0f;
  };

  // What --pick counts
  struct PickCounts {
    uint32_t frames = 0;
    uint32_t flagged = 0;
    uint32_t named = 0;
  };

  bool parseSwitch(const std::string_view flag,
                   Options& options)
  {
    const std::array<std::pair<std::string_view, bool*>, 6> switches {{
      { "--raster", &options.raster },
      { "--many", &options.many },
      { "--skin", &options.skin },
      { "--script", &options.script },
      { "--outline", &options.outline },
      { "--pick", &options.pick }
    }};

    for (const auto& [name, value] : switches)
    {
      if (flag == name)
      {
        *value = true;
        return true;
      }
    }

    return parseShadingFlag(flag, options.shading);
  }

  void parseValue(const std::string_view flag,
                  const std::string& value,
                  Options& options)
  {
    if (flag == "--still") options.still = static_cast<uint32_t>(std::stoul(value));
    else if (flag == "--frames") options.frames = static_cast<uint32_t>(std::stoul(value));
    else if (flag == "--blend") options.blend = std::stof(value);
    else if (flag == "--layer") options.layer = std::stof(value);
    else if (flag == "--debug-view") options.debugView = parseDebugView(value);
    else throw std::invalid_argument("unknown option " + std::string(flag));
  }

  Options parseOptions(const int argc,
                       char** argv)
  {
    Options options;

    for (int i = 1; i < argc; ++i)
    {
      const std::string_view flag = argv[i];

      if (parseSwitch(flag, options)) continue;

      if (i + 1 >= argc)
      {
        throw std::invalid_argument(std::string(flag) + " needs a value");
      }

      parseValue(flag, argv[++i], options);
    }

    constexpr uint64_t minimumFrames = FrameReport::s_warmupFrames + FrameReport::s_minimumCounted + 10;

    if (options.frames != 0 && options.frames < minimumFrames)
    {
      throw std::invalid_argument("--frames takes at least " + std::to_string(minimumFrames));
    }

    return options;
  }

  vke::EngineConfig createConfig(const Options& options)
  {
    return {
      .window {
        .width = 800,
        .height = 600,
        .title = "Rigged Model",
        .closeOnEscape = true
      },
      .imGui {
        .useDockspace = false
      },
      .rendering {
        .rayTracingEnabled = !options.raster
      }
    };
  }

  std::shared_ptr<vke::RenderObject> createFloor(vke::AssetManager& assets,
                                                 const float half)
  {
    const std::array<glm::vec3, 4> corners {{
      { half, 0.0f, -half }, { -half, 0.0f, -half }, { -half, 0.0f, half }, { half, 0.0f, half }
    }};
    constexpr std::array<uint32_t, 6> indices { 0u, 1u, 2u, 0u, 2u, 3u };
    std::vector<vke::Vertex> vertices;

    for (const glm::vec3& corner : corners)
    {
      vertices.push_back({ .pos = corner, .normal = { 0.0f, 1.0f, 0.0f }, .texCoord = { 0.0f, 0.0f } });
    }

    return assets.loadRenderObject(assets.loadTexture("assets/textures/white.png"),
                                   assets.loadTexture("assets/textures/blank_specular.png"),
                                   assets.createModel(vertices, indices));
  }

  size_t findBone(const vke::RiggedModel& model,
                  const std::string_view name)
  {
    const auto bones = model.getBones();

    for (size_t i = 0; i < bones.size(); ++i)
    {
      if (bones[i].name == name) return i;
    }

    throw std::runtime_error("the rig has no bone " + std::string(name));
  }

  void copyRest(const std::span<const vke::RigBone> bones,
                std::vector<vke::BoneTransform>& pose)
  {
    pose.clear();

    for (const vke::RigBone& bone : bones)
    {
      pose.push_back(bone.rest);
    }
  }

  // Poses a bone turned from its rest about its own z axis
  void turn(const std::span<const vke::RigBone> bones,
            std::vector<vke::BoneTransform>& pose,
            const size_t bone,
            const float angle)
  {
    pose[bone] = vke::turnFromRest(bones[bone].rest, glm::angleAxis(angle, glm::vec3(0.0f, 0.0f, 1.0f)));
  }

  void createRaisedPose(Scene& scene)
  {
    const auto bones = scene.model->getBones();
    copyRest(bones, scene.raised);

    turn(bones, scene.raised, scene.bones.upperArm, glm::radians(80.0f));
    turn(bones, scene.raised, scene.bones.forearm, glm::radians(20.0f));
    // Its rest mirrors it, so the same turn mirrors the upper arm's
    turn(bones, scene.raised, scene.bones.mirroredArm, glm::radians(80.0f));

    scene.oneArm = vke::subtreeWeights(bones, scene.bones.upperArm);
  }

  void createRigs(vke::AssetManager& assets,
                  const Options& options,
                  Scene& scene)
  {
    if (!vke::modelFileHasRig(s_rigPath))
    {
      throw std::runtime_error("the model file is not read as a rig");
    }

    vke::RiggedModelFile file = vke::readRiggedModelFile(s_rigPath, { 1.0f, 0.0f, 0.0f, 0.0f });

    if (options.skin)
    {
      wearSleeves(file);
    }

    scene.model = assets.loadRiggedModel(std::move(file));
    scene.bones = { findBone(*scene.model, "upperArm"), findBone(*scene.model, "forearm"),
                    findBone(*scene.model, "mirroredArm") };
    createRaisedPose(scene);

    const auto texture = assets.loadTexture("assets/textures/white.png");
    const auto specular = assets.loadTexture("assets/textures/blank_specular.png");
    const uint32_t side = options.many ? 10u : 1u;

    for (uint32_t i = 0; i < side * side; ++i)
    {
      const auto rig = assets.loadRiggedObject(texture, specular, scene.model);

      if (options.many)
      {
        rig->setPosition({ 4.0f * (static_cast<float>(i % side) - 4.5f), 0.0f,
                           3.0f * (static_cast<float>(i / side) - 4.5f) });
      }

      scene.rigs.push_back(rig);
    }

    // The sixth of the last row, which is the nearest
    scene.subject = scene.rigs[options.many ? side * (side - 1) + 5 : 0];
  }

  Scene createScene(const vke::VulkanEngine& renderer,
                    const Options& options)
  {
    const auto lighting = renderer.getLightingManager();

    Scene scene;
    scene.floor = createFloor(*renderer.getAssetManager(), options.many ? 30.0f : 6.0f);
    scene.lights = {
      lighting->createDirectionalLight(glm::normalize(glm::vec3(0.5f, -1.0f, -0.6f)), glm::vec3(1.0f), 0.018f, 0.4f,
                                       0.0f),
      lighting->createPointLight({ -2.0f, 3.0f, 2.5f }, { 1.0f, 0.7f, 0.4f }, 0.01f, 0.4f, 0.0f)
    };

    createRigs(*renderer.getAssetManager(), options, scene);

    return scene;
  }

  void poseRig(Scene& scene,
               vke::RiggedObject& rig,
               const Sliders& sliders,
               const float time)
  {
    const auto bones = scene.model->getBones();
    copyRest(bones, scene.local);

    const float shoulder = 0.6f * std::sin(time);

    turn(bones, scene.local, scene.bones.upperArm, shoulder + sliders.shoulder);
    turn(bones, scene.local, scene.bones.forearm, 0.6f + 0.6f * std::sin(1.7f * time) + sliders.elbow);
    turn(bones, scene.local, scene.bones.mirroredArm, shoulder + sliders.mirroredShoulder);

    vke::blendPoses(scene.local, scene.raised, sliders.raiseBoth, scene.local);
    vke::layerPose(scene.local, scene.raised, scene.oneArm, sliders.raiseOne, scene.local);

    scene.posed.resize(bones.size());
    vke::resolveModelPose(bones, scene.local, scene.posed);
    rig.setPose(scene.posed);
  }

  void poseRigs(Scene& scene,
                const Sliders& sliders,
                const float time)
  {
    for (size_t i = 0; i < scene.rigs.size(); ++i)
    {
      poseRig(scene, *scene.rigs[i], sliders, time + 0.37f * static_cast<float>(i));
    }
  }

  void displayGui(Sliders& sliders,
                  bool& outline)
  {
    ImGui::SetNextWindowPos({ 10.0f, 10.0f }, ImGuiCond_FirstUseEver);
    ImGui::Begin("Rig", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::SliderAngle("Shoulder", &sliders.shoulder, -90.0f, 90.0f);
    ImGui::SliderAngle("Elbow", &sliders.elbow, -90.0f, 90.0f);
    ImGui::SliderAngle("Mirrored shoulder", &sliders.mirroredShoulder, -90.0f, 90.0f);
    // Clamped when typed too, as a weight outside [0, 1] is refused
    ImGui::SliderFloat("Raise both arms", &sliders.raiseBoth, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Raise one arm", &sliders.raiseOne, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::Checkbox("Outline", &outline);
    ImGui::End();
  }

  void placeCamera(vke::View& view,
                   const Options& options)
  {
    const glm::vec3 position = options.many ? glm::vec3(0.0f, 14.0f, 30.0f) : glm::vec3(0.0f, 2.5f, 6.0f);
    const glm::vec3 target = options.many ? glm::vec3(0.0f) : glm::vec3(0.0f, 1.2f, 0.0f);
    view.setCameraParameters(position, glm::lookAt(position, target, { 0.0f, 1.0f, 0.0f }));
  }

  // Puts the cursor on the middle of the subject's forearm in the view, which fills the window
  void aimAtForearm(const vke::View& view,
                    const Scene& scene,
                    Cursor& cursor)
  {
    const auto rect = view.getRect();
    glm::mat4 projection = glm::perspective(glm::radians(view.getFieldOfView()), rect.width / rect.height,
                                            view.getNearPlane(), view.getFarPlane());
    projection[1][1] *= -1.0f;

    const glm::mat4 model = glm::translate(glm::mat4(1.0f), scene.subject->getPosition()) *
                            vke::toMatrix(scene.subject->getPose()[scene.bones.forearm]);
    const glm::vec4 clip = projection * view.getViewMatrix() * model * glm::vec4(0.5f, 0.0f, 0.0f, 1.0f);

    cursor.x = rect.x + (clip.x / clip.w * 0.5f + 0.5f) * rect.width;
    cursor.y = rect.y + (clip.y / clip.w * 0.5f + 0.5f) * rect.height;
  }

  // Queued after the window's own mouse events, so it wins; the real cursor is not touched
  void addCursorHook(Cursor& cursor)
  {
    ImGuiContextHook hook;
    hook.Type = ImGuiContextHookType_NewFramePre;
    hook.UserData = &cursor;
    hook.Callback = [](ImGuiContext* context, ImGuiContextHook* self) {
      const auto* position = static_cast<const Cursor*>(self->UserData);
      context->IO.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
      context->IO.AddMousePosEvent(position->x, position->y);
    };

    ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);
  }

  void submitScene(const vke::VulkanEngine& renderer,
                   const Scene& scene,
                   const bool outline,
                   bool* picked)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    r3d->renderObject(scene.floor, vke::PipelineType::object);

    for (const auto& rig : scene.rigs)
    {
      r3d->renderRiggedObject(rig, vke::PipelineType::object, rig == scene.subject ? picked : nullptr);
    }

    if (outline)
    {
      r3d->renderRiggedOutline(scene.subject, { 1.0f, 0.5f, 0.0f, 1.0f });
    }

    for (const auto& light : scene.lights)
    {
      renderer.getLightingManager()->renderLight(light);
    }
  }

  // What the last render resolved, of a frame a few before it, and before the next one's submissions
  void countPick(const vke::VulkanEngine& renderer,
                 const Scene& scene,
                 const bool picked,
                 PickCounts& counts)
  {
    const auto result = renderer.getRenderingManager()->getRenderer3D()->getPickResult();

    ++counts.frames;
    counts.flagged += picked ? 1u : 0u;
    counts.named += picked && result && result->riggedObject == scene.subject ? 1u : 0u;
  }

  // Every frame that set the flag must name the rig, and all but the first few must, whose picks were not read back yet
  bool printPicks(const PickCounts& counts)
  {
    constexpr uint32_t leadIn = 10;

    std::cout << "rig picked in " << counts.flagged << " of " << counts.frames << " frames, and named by getPickResult in "
              << counts.named << " of them\n";

    const bool passed = counts.flagged > 0 && counts.flagged + leadIn >= counts.frames &&
                        counts.named == counts.flagged;

    if (!passed)
    {
      std::cout << "FAIL: frames missed the rig, or a pick did not name it\n";
    }

    return passed;
  }

  std::shared_ptr<vke::View> createSceneView(const vke::VulkanEngine& renderer,
                                             const Options& options)
  {
    const auto view = renderer.getRenderingManager()->createView(testView({
      .name = "Scene View",
      .presentation = vke::ViewPresentation::mainWindow
    }));
    view->setShading(options.shading);

    auto postProcess = view->getPostProcessSettings();
    postProcess.debugView = options.debugView;
    view->setPostProcessSettings(postProcess);

    return view;
  }

  // Until --still stops it
  void swingRigs(Scene& scene,
                 const Options& options,
                 const Sliders& sliders,
                 const uint32_t frame)
  {
    if (options.still && frame >= *options.still)
    {
      return;
    }

    const double time = options.script ? frame / 40.0 : ImGui::GetTime() * 1.5;
    poseRigs(scene, sliders, static_cast<float>(time));
  }

  void runFrames(vke::VulkanEngine& renderer,
                 vke::View& view,
                 Scene& scene,
                 const Options& options,
                 PickCounts& picks,
                 FrameReport& report)
  {
    // Static, as the context keeps the hook until the engine is gone
    static Cursor cursor;

    if (options.pick)
    {
      addCursorHook(cursor);
    }

    Sliders sliders { .raiseBoth = options.blend, .raiseOne = options.layer };
    bool outline = options.outline;
    bool picked = false;

    for (uint32_t frame = 0; renderer.isActive() && (options.frames == 0 || frame < options.frames); ++frame)
    {
      placeCamera(view, options);
      displayGui(sliders, outline);
      swingRigs(scene, options, sliders, frame);

      if (options.pick && view.getRect().height > 0.0f)
      {
        aimAtForearm(view, scene, cursor);
      }

      submitScene(renderer, scene, outline, options.pick ? &picked : nullptr);
      renderer.render();

      countPick(renderer, scene, picked, picks);
      report.record(renderer);
    }
  }

  bool run(const Options& options)
  {
    vke::VulkanEngine renderer(testConfig(createConfig(options)));
    const auto view = createSceneView(renderer, options);

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    renderer.getRenderingManager()->getRenderer3D()->disableGrid();

    Scene scene = createScene(renderer, options);
    PickCounts picks;
    FrameReport report;

    runFrames(renderer, *view, scene, options, picks, report);

    const bool picksPassed = !options.pick || printPicks(picks);
    const bool framesPassed = options.frames == 0 || report.print();

    return picksPassed && framesPassed;
  }

} // namespace

int main(int argc,
         char** argv)
{
  takeSharedFlags(argc, argv);

#ifdef _MSC_VER
  // A failed assert or abort must not leave a modal dialog behind in a scripted run.
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
  for (const int type : { _CRT_WARN, _CRT_ERROR, _CRT_ASSERT })
  {
    _CrtSetReportMode(type, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
  }
#endif

  try
  {
    return run(parseOptions(argc, argv)) ? EXIT_SUCCESS : EXIT_FAILURE;
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }
}
