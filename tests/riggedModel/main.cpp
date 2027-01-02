// A rigged model of boxes on a floor: a body, an upper arm with a forearm, and an arm that a node of negative scale
// mirrors. The arms swing, and the sliders turn them further. Two more sliders blend the swing with a pose of raised
// arms, both of them or the upper arm's alone.
//
// --raster           draws without ray tracing
// --many             100 instances in a grid, each posed differently
// --mixed            gives every other rig another skeleton, an arm cut from a skinned mesh, with other bones at other
//                    indices and turned at rest; four rigs without --many
// --script           swings by the frame number instead of the time
// --blend F          starts "Raise both arms" at F, 0 to 1
// --layer F          starts "Raise one arm" at F, 0 to 1
// --skin             draws the arms as skinned tubes instead of boxes, and the arm of --mixed whole instead of cut
// --shapes           with --skin, swells the first arm with two shape keys, also after --still
// --smooth           with --skin, smooths the skins in their pose, until "Smooth" is cleared
// --hard             with --skin, has the first arm bend from one vertex to the next, as a badly weighted one does
// --still N          stops posing after N frames; with 200 and --frames 400, the static shadow BLAS would take the parts
//                    in while frames are counted, were they not kept out of it
// --hold             with --many or --mixed, stops posing two of every four rigs after 100 frames, with --mixed one of
//                    each skeleton, while the others go on; --shapes goes on for all
// --mix-up           shows each rig in the pose that the one two further has, or would have, for a run with --pick that
//                    has to fail; not with --blend 1 or --layer 1, which give all the same pose
// --mirror           makes the floor a mirror, for the reflections of a traced view
// --outline          outlines the rig (of several, the one --pick aims at)
// --pick             puts the cursor, for the engine only, on the forearm and prints how often the rig was picked; with
//                    --mixed on four rigs in turn, two of each skeleton. Fails when a frame picked or named another
//                    rig, or more than a few picked none, but for the first few of each turn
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
#include <algorithm>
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
  constexpr const char* s_armPath = "assets/models/rig_arm_skinned.gltf";

  // How long --pick aims at a rig before the next one's turn, and the frames of a turn whose picks may still be of the
  // turn before, as they are read back late
  constexpr uint32_t s_pickTurnFrames = 60;
  constexpr uint32_t s_pickLeadIn = 10;
  // Of a subject's frames, as now and then a single one picks nothing
  constexpr uint32_t s_pickMissesAllowed = 3;

  // The frame from which --hold has rigs keep their pose
  constexpr uint32_t s_holdFrame = 100;

  // How far along in the swing each rig is ahead of the one before it
  constexpr float s_rigPhase = 0.37f;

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
    bool shapes = false;
    bool smooth = false;
    bool hard = false;
    bool mixed = false;
    bool hold = false;
    bool mixUp = false;
    bool script = false;
    bool mirror = false;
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
    // Not every skeleton has one
    std::optional<size_t> mirroredArm;
  };

  struct Skeleton {
    std::shared_ptr<vke::RiggedModel> model;
    Bones bones;
    std::vector<vke::BoneTransform> raised;
    // The bones of the upper arm and below
    std::vector<float> oneArm;
    // How its rigs stand at their place in the grid
    glm::vec3 offset { 0.0f };
    glm::quat facing { 1.0f, 0.0f, 0.0f, 0.0f };
    float scale = 1.0f;
  };

  struct Rig {
    std::shared_ptr<vke::RiggedObject> object;
    // Of Scene::skeletons
    size_t skeleton = 0;
    // Where the app last posed it, in model space. --pick aims by this and not by getPose, so that a rig drawn in
    // another's pose is missed, unless --blend or --layer gives both the same.
    vke::BoneTransform forearm;
    bool picked = false;
  };

  struct Scene {
    std::vector<Skeleton> skeletons;
    std::vector<Rig> rigs;
    // The ones --pick aims at in turn and --outline outlines, by index: in the front row, so that nothing hides them
    std::vector<size_t> subjects;
    std::shared_ptr<vke::RenderObject> floor;
    std::array<std::shared_ptr<vke::Light>, 2> lights;
    // Reused by every rig's pose
    std::vector<vke::BoneTransform> local;
    std::vector<vke::BoneTransform> posed;
  };

  // Where --pick puts the cursor
  struct Cursor {
    float x = 0.0f;
    float y = 0.0f;
  };

  // What --pick counts of one subject
  struct PickCounts {
    uint32_t frames = 0;
    // Its flag alone was set, and getPickResult named it
    uint32_t picked = 0;
    // No flag was set and nothing named
    uint32_t missed = 0;
  };

  bool parseSwitch(const std::string_view flag,
                   Options& options)
  {
    const std::array<std::pair<std::string_view, bool*>, 13> switches {{
      { "--raster", &options.raster },
      { "--many", &options.many },
      { "--skin", &options.skin },
      { "--shapes", &options.shapes },
      { "--smooth", &options.smooth },
      { "--hard", &options.hard },
      { "--mixed", &options.mixed },
      { "--hold", &options.hold },
      { "--mix-up", &options.mixUp },
      { "--script", &options.script },
      { "--mirror", &options.mirror },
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

    if (options.hold && !options.many && !options.mixed)
    {
      throw std::invalid_argument("--hold needs --many or --mixed, as a single rig has no others that go on");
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

  void createRaisedPose(Skeleton& skeleton)
  {
    const auto bones = skeleton.model->getBones();
    copyRest(bones, skeleton.raised);

    turn(bones, skeleton.raised, skeleton.bones.upperArm, glm::radians(80.0f));
    turn(bones, skeleton.raised, skeleton.bones.forearm, glm::radians(20.0f));

    if (skeleton.bones.mirroredArm)
    {
      // Its rest mirrors it, so the same turn mirrors the upper arm's
      turn(bones, skeleton.raised, *skeleton.bones.mirroredArm, glm::radians(80.0f));
    }

    skeleton.oneArm = vke::subtreeWeights(bones, skeleton.bones.upperArm);
  }

  Skeleton loadSkeleton(vke::AssetManager& assets,
                        const char* path,
                        const Options& options)
  {
    if (!vke::modelFileHasRig(path))
    {
      throw std::runtime_error(std::string(path) + " is not read as a rig");
    }

    vke::RiggedModelFile file = vke::readRiggedModelFile(path, { 1.0f, 0.0f, 0.0f, 0.0f }, vke::defaultClipSampleRate,
                                                         options.skin ? vke::SkinnedMeshes::keep
                                                                      : vke::SkinnedMeshes::cut);

    if (options.skin && !file.skin)
    {
      wearSleeves(file, options.hard);
    }

    if (options.smooth && file.skin)
    {
      file.skin->smoothingReach = s_sleeveSmoothing;
    }

    Skeleton skeleton;
    skeleton.model = assets.loadRiggedModel(std::move(file));
    skeleton.bones.upperArm = findBone(*skeleton.model, "upperArm");
    skeleton.bones.forearm = findBone(*skeleton.model, "forearm");

    return skeleton;
  }

  void createSkeletons(vke::AssetManager& assets,
                       const Options& options,
                       Scene& scene)
  {
    scene.skeletons.push_back(loadSkeleton(assets, s_rigPath, options));
    scene.skeletons.back().bones.mirroredArm = findBone(*scene.skeletons.back().model, "mirroredArm");

    if (options.mixed)
    {
      Skeleton arm = loadSkeleton(assets, s_armPath, options);
      // Over five units long in the file. It is flat and its forearm is turned at rest, so it is turned back to show
      // the camera its face and not its edge, and then put with its shoulder one unit above the floor.
      arm.scale = 0.4f;
      arm.facing = glm::angleAxis(glm::radians(-45.0f), glm::vec3(0.0f, 1.0f, 0.0f));
      arm.offset = glm::vec3(0.0f, 1.0f, 0.0f) -
                   arm.facing * (arm.scale * arm.model->getRestPose()[arm.bones.upperArm].translation);
      scene.skeletons.push_back(std::move(arm));
    }

    for (Skeleton& skeleton : scene.skeletons)
    {
      createRaisedPose(skeleton);
    }
  }

  void createRigs(vke::AssetManager& assets,
                  const Options& options,
                  Scene& scene)
  {
    createSkeletons(assets, options, scene);

    const auto texture = assets.loadTexture("assets/textures/white.png");
    const auto specular = assets.loadTexture("assets/textures/blank_specular.png");
    const uint32_t columns = options.many ? 10u : options.mixed ? 4u : 1u;
    const uint32_t rows = options.many ? 10u : 1u;

    for (uint32_t i = 0; i < columns * rows; ++i)
    {
      const uint32_t column = i % columns;
      const uint32_t row = i / columns;
      const glm::vec3 place(4.0f * static_cast<float>(column) - 2.0f * static_cast<float>(columns - 1), 0.0f,
                            3.0f * static_cast<float>(row) - 1.5f * static_cast<float>(rows - 1));
      const size_t index = (column + row) % scene.skeletons.size();
      const Skeleton& skeleton = scene.skeletons[index];
      const auto object = assets.loadRiggedObject(texture, specular, skeleton.model);

      object->setScale(skeleton.scale);
      object->setOrientationQuat(skeleton.facing);
      object->setPosition(skeleton.offset + place);
      // The arm's mesh is flat
      object->setTwoSided(index != 0);

      scene.rigs.push_back({ .object = object, .skeleton = index,
                             .forearm = skeleton.model->getRestPose()[skeleton.bones.forearm] });
    }

    // From the middle of the last row, which is the nearest
    const size_t first = !options.many ? 0 : options.mixed ? 93 : 95;

    for (size_t i = 0; i < (options.mixed ? 4u : 1u); ++i)
    {
      scene.subjects.push_back(first + i);
    }
  }

  Scene createScene(const vke::VulkanEngine& renderer,
                    const Options& options)
  {
    const auto lighting = renderer.getLightingManager();

    Scene scene;
    scene.floor = createFloor(*renderer.getAssetManager(), options.many ? 30.0f : options.mixed ? 12.0f : 6.0f);
    scene.floor->setReflectivity(options.mirror ? 0.7f : 0.0f);
    scene.lights = {
      lighting->createDirectionalLight(glm::normalize(glm::vec3(0.5f, -1.0f, -0.6f)), glm::vec3(1.0f), 0.018f, 0.4f,
                                       0.0f),
      lighting->createPointLight({ -2.0f, 3.0f, 2.5f }, { 1.0f, 0.7f, 0.4f }, 0.01f, 0.4f, 0.0f)
    };

    createRigs(*renderer.getAssetManager(), options, scene);

    return scene;
  }

  // Leaves the rig's pose at the time in Scene::posed
  void resolvePose(Scene& scene,
                   const Rig& rig,
                   const Sliders& sliders,
                   const float time)
  {
    const Skeleton& skeleton = scene.skeletons[rig.skeleton];
    const auto bones = skeleton.model->getBones();
    copyRest(bones, scene.local);

    const float shoulder = 0.6f * std::sin(time);

    turn(bones, scene.local, skeleton.bones.upperArm, shoulder + sliders.shoulder);
    turn(bones, scene.local, skeleton.bones.forearm, 0.6f + 0.6f * std::sin(1.7f * time) + sliders.elbow);

    if (skeleton.bones.mirroredArm)
    {
      turn(bones, scene.local, *skeleton.bones.mirroredArm, shoulder + sliders.mirroredShoulder);
    }

    vke::blendPoses(scene.local, skeleton.raised, sliders.raiseBoth, scene.local);
    vke::layerPose(scene.local, skeleton.raised, skeleton.oneArm, sliders.raiseOne, scene.local);

    scene.posed.resize(bones.size());
    vke::resolveModelPose(bones, scene.local, scene.posed);
  }

  void poseRigs(Scene& scene,
                const Options& options,
                const Sliders& sliders,
                const float time,
                const uint32_t frame)
  {
    for (size_t i = 0; i < scene.rigs.size(); ++i)
    {
      // Of those that --pick aims at too, and one of each skeleton, as they alternate
      if (options.hold && frame >= s_holdFrame && i % 4 >= 2)
      {
        continue;
      }

      Rig& rig = scene.rigs[i];
      const float rigTime = time + s_rigPhase * static_cast<float>(i);
      resolvePose(scene, rig, sliders, rigTime);
      rig.forearm = scene.posed[scene.skeletons[rig.skeleton].bones.forearm];

      if (options.mixUp)
      {
        // Skeletons alternate, so the rig two further has the same one
        resolvePose(scene, rig, sliders, rigTime + 2.0f * s_rigPhase);
      }

      rig.object->setPose(scene.posed);
    }
  }

  // Only for rigs that were loaded to be smoothed
  void displaySmoothing(const Scene& scene,
                        const Options& options)
  {
    if (!options.smooth)
    {
      return;
    }

    bool smoothed = scene.rigs.front().object->isSmoothed();
    ImGui::Begin("Rig");

    if (ImGui::Checkbox("Smooth", &smoothed))
    {
      for (const Rig& rig : scene.rigs)
      {
        rig.object->setSmoothed(smoothed);
      }
    }

    ImGui::End();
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
    const glm::vec3 position = options.many ? glm::vec3(0.0f, 14.0f, 30.0f)
                             : options.mixed ? glm::vec3(0.0f, 4.0f, 14.0f) : glm::vec3(0.0f, 2.5f, 6.0f);
    const glm::vec3 target = options.many ? glm::vec3(0.0f) : glm::vec3(0.0f, 1.2f, 0.0f);
    view.setCameraParameters(position, glm::lookAt(position, target, { 0.0f, 1.0f, 0.0f }));
  }

  // Puts the cursor on the middle of the rig's forearm in the view, which fills the window
  void aimAtForearm(const vke::View& view,
                    const Rig& rig,
                    Cursor& cursor)
  {
    const auto rect = view.getRect();
    glm::mat4 projection = glm::perspective(glm::radians(view.getFieldOfView()), rect.width / rect.height,
                                            view.getNearPlane(), view.getFarPlane());
    projection[1][1] *= -1.0f;

    const glm::mat4 model = glm::translate(glm::mat4(1.0f), rig.object->getPosition()) *
                            glm::mat4(rig.object->getOrientationQuat()) *
                            glm::scale(glm::mat4(1.0f), rig.object->getScale()) * vke::toMatrix(rig.forearm);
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
                   Scene& scene,
                   const Rig& subject,
                   const bool outline,
                   const bool pick)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    r3d->renderObject(scene.floor, vke::PipelineType::object);

    for (Rig& rig : scene.rigs)
    {
      r3d->renderRiggedObject(rig.object, vke::PipelineType::object, pick ? &rig.picked : nullptr);
    }

    if (outline)
    {
      r3d->renderRiggedOutline(subject.object, { 1.0f, 0.5f, 0.0f, 1.0f });
    }

    for (const auto& light : scene.lights)
    {
      renderer.getLightingManager()->renderLight(light);
    }
  }

  // What the last render resolved, of a frame a few before it, and before the next one's submissions
  void countPick(const vke::VulkanEngine& renderer,
                 const Scene& scene,
                 const Rig& subject,
                 PickCounts& counts)
  {
    const auto result = renderer.getRenderingManager()->getRenderer3D()->getPickResult();
    const auto flagged = std::ranges::count_if(scene.rigs, [](const Rig& rig) { return rig.picked; });

    ++counts.frames;
    counts.picked += subject.picked && flagged == 1 && result && result->riggedObject == subject.object ? 1u : 0u;
    counts.missed += flagged == 0 && !result ? 1u : 0u;
  }

  bool printPicks(const Scene& scene,
                  const std::vector<PickCounts>& picks)
  {
    bool passed = true;

    for (size_t i = 0; i < picks.size(); ++i)
    {
      const PickCounts& counts = picks[i];
      const Rig& rig = scene.rigs[scene.subjects[i]];

      std::cout << "rig " << scene.subjects[i] << " of " << scene.skeletons[rig.skeleton].model->getBones().size()
                << " bones picked alone and named in " << counts.picked << " of " << counts.frames << " frames, nothing in "
                << counts.missed << '\n';

      passed = passed && counts.picked > 0 && counts.missed <= s_pickMissesAllowed &&
               counts.picked + counts.missed == counts.frames;
    }

    if (!passed)
    {
      std::cout << "FAIL: a rig was never picked, too many frames missed it, or one picked another\n";
    }

    return passed;
  }

  // Whether the picks read back in the frame are of the current turn. A single subject has one turn that never ends.
  bool isPickSettled(const Scene& scene,
                     const uint32_t frame)
  {
    return (scene.subjects.size() > 1 ? frame % s_pickTurnFrames : frame) >= s_pickLeadIn;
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

  // Each rig that has the shape keys at its own point of the cycle
  void swellRigs(const Scene& scene,
                 const float time)
  {
    for (size_t i = 0; i < scene.rigs.size(); ++i)
    {
      const float turn = 1.3f * time + static_cast<float>(i);
      const std::array weights { 0.5f - 0.5f * std::cos(turn), 0.5f - 0.5f * std::sin(turn) };

      if (scene.rigs[i].object->getShapeWeights().size() == weights.size())
      {
        scene.rigs[i].object->setShapeWeights(weights);
      }
    }
  }

  // Until --still stops it, which the shape keys go on after
  void swingRigs(Scene& scene,
                 const Options& options,
                 const Sliders& sliders,
                 const uint32_t frame)
  {
    const double time = options.script ? frame / 40.0 : ImGui::GetTime() * 1.5;

    if (options.shapes)
    {
      swellRigs(scene, static_cast<float>(time));
    }

    if (options.still && frame >= *options.still)
    {
      return;
    }

    poseRigs(scene, options, sliders, static_cast<float>(time), frame);
  }

  void runFrames(vke::VulkanEngine& renderer,
                 vke::View& view,
                 Scene& scene,
                 const Options& options,
                 std::vector<PickCounts>& picks,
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

    for (uint32_t frame = 0; renderer.isActive() && (options.frames == 0 || frame < options.frames); ++frame)
    {
      placeCamera(view, options);
      displayGui(sliders, outline);
      displaySmoothing(scene, options);
      swingRigs(scene, options, sliders, frame);

      const size_t current = options.pick ? frame / s_pickTurnFrames % scene.subjects.size() : 0;
      const Rig& subject = scene.rigs[scene.subjects[current]];

      if (options.pick && view.getRect().height > 0.0f)
      {
        aimAtForearm(view, subject, cursor);
      }

      submitScene(renderer, scene, subject, outline, options.pick);
      renderer.render();

      if (options.pick && isPickSettled(scene, frame))
      {
        countPick(renderer, scene, subject, picks[current]);
      }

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
    std::vector<PickCounts> picks(scene.subjects.size());
    FrameReport report;

    runFrames(renderer, *view, scene, options, picks, report);

    const bool picksPassed = !options.pick || printPicks(scene, picks);
    const bool framesPassed = options.frames == 0 || report.print(options.skin && (!options.still || options.shapes));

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
