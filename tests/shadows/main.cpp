#include "../common/frameTimes.h"
#include "../common/gui.h"
#include "../common/multisampling.h"
#include "../common/pipelineGui.h"
#include "../common/shadowQuality.h"
#include "../common/testConfig.h"
#include <source/components/lighting/LightingManager.h>
#include <source/components/renderingManager/PostProcess.h>
#include <source/components/renderingManager/View.h>
#include <source/components/lighting/lights/DirectionalLight.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/camera/Camera.h>
#include <source/components/renderingManager/renderer3D/foliage/Swordfern.h>
#include <source/components/window/Window.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/VulkanEngine.h>
#include <imgui.h>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/trigonometric.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

void setupScene(const vke::VulkanEngine& renderer,
                std::vector<std::shared_ptr<vke::RenderObject>>& objects,
                std::vector<std::shared_ptr<vke::Light>>& lights,
                float lightRange,
                bool sun,
                int cascades,
                float shadowDistance,
                const vke::ShadowBias& shadowBias,
                float shadowFilterRadius,
                const glm::vec3& sunDirection,
                bool secondView);

void renderScene(vke::VulkanEngine& renderer,
                 const std::shared_ptr<vke::ImGuiInstance>& gui,
                 const std::vector<std::shared_ptr<vke::RenderObject>>& objects,
                 const std::vector<std::shared_ptr<vke::Light>>& lights);

namespace {

  // Three comma separated finite numbers that are not negative
  vke::ShadowBias parseShadowBias(const std::string& text)
  {
    const auto malformed = [] {
      return std::invalid_argument("--shadow-bias needs three comma separated numbers, not negative: C,S,N");
    };

    float values[3];
    size_t start = 0;

    for (int term = 0; term < 3; term++)
    {
      const size_t end = term < 2 ? text.find(',', start) : text.size();

      if (end == std::string::npos || end == start)
      {
        throw malformed();
      }

      size_t used = 0;

      try
      {
        values[term] = std::stof(text.substr(start, end - start), &used);
      }
      catch (const std::logic_error&)
      {
        throw malformed();
      }

      if (used != end - start)
      {
        throw malformed();
      }

      start = end + 1;
    }

    const vke::ShadowBias bias { values[0], values[1], values[2] };

    if (!vke::isValidShadowBias(bias))
    {
      throw malformed();
    }

    return bias;
  }

  // A finite number that is not negative
  float parseShadowFilterRadius(const std::string& text)
  {
    const auto malformed = [] {
      return std::invalid_argument("--shadow-filter needs a number of texels from 0 to 64");
    };

    size_t used = 0;
    float radius = 0.0f;

    try
    {
      radius = std::stof(text, &used);
    }
    catch (const std::logic_error&)
    {
      throw malformed();
    }

    if (used != text.size() || !vke::isValidShadowFilterRadius(radius))
    {
      throw malformed();
    }

    return radius;
  }

  vke::TonemapOperator parseTonemapOperator(const std::string& text)
  {
    if (text == "clamp") return vke::TonemapOperator::clamp;
    if (text == "reinhard") return vke::TonemapOperator::reinhard;
    if (text == "aces") return vke::TonemapOperator::acesFitted;
    if (text == "neutral") return vke::TonemapOperator::khronosPbrNeutral;

    throw std::invalid_argument("--tonemap must be clamp, reinhard, aces or neutral");
  }

  // A finite number of EV within the range the settings allow
  float parseExposureEv(const std::string& text)
  {
    const auto malformed = [] {
      return std::invalid_argument("--exposure needs a number of EV from -64 to 64");
    };

    size_t used = 0;
    float ev = 0.0f;

    try
    {
      ev = std::stof(text, &used);
    }
    catch (const std::logic_error&)
    {
      throw malformed();
    }

    if (used != text.size() || !(std::fabs(ev) <= vke::s_maxExposureEv))
    {
      throw malformed();
    }

    return ev;
  }

  const char* flagValue(const int argc,
                        char** argv,
                        int& i)
  {
    if (i + 1 >= argc)
    {
      throw std::invalid_argument(std::string(argv[i]) + " needs a value");
    }

    return argv[++i];
  }

  // The direction a sun travels when it stands at the given elevation above the horizon, in degrees
  glm::vec3 parseSunDirection(const std::string& value)
  {
    size_t used = 0;
    const float elevation = std::stof(value, &used);

    if (used != value.size())
    {
      throw std::invalid_argument("--sun-elevation must be a number of degrees");
    }

    if (!(elevation > 0.0f && elevation <= 90.0f))
    {
      throw std::invalid_argument("--sun-elevation must be greater than 0 and at most 90");
    }

    const float radians = glm::radians(elevation);

    return glm::normalize(glm::vec3(std::cos(radians) * 0.8f, -std::sin(radians), std::cos(radians) * 0.6f));
  }

  // Reads --tonemap OP, --exposure EV, --auto-exposure and --debug-view NAME (parseDebugView) into the settings; false
  // when argv[i] is another flag
  bool parsePostProcessFlag(const int argc,
                            char** argv,
                            int& i,
                            vke::PostProcessSettings& settings)
  {
    const std::string flag = argv[i];

    if (flag == "--auto-exposure")
    {
      settings.exposure.mode = vke::ExposureMode::automatic;
    }
    else if (flag == "--tonemap")
    {
      settings.tonemap = parseTonemapOperator(flagValue(argc, argv, i));
    }
    else if (flag == "--exposure")
    {
      settings.exposure.exposureEv = parseExposureEv(flagValue(argc, argv, i));
    }
    else if (flag == "--debug-view")
    {
      settings.debugView = parseDebugView(flagValue(argc, argv, i));
    }
    else
    {
      return false;
    }

    return true;
  }

  // A finite number of at least 0
  float parseNonNegative(const std::string& text,
                         const char* flag)
  {
    const auto malformed = [flag] {
      return std::invalid_argument(std::string(flag) + " needs a number of at least 0");
    };

    size_t used = 0;
    float value = 0.0f;

    try
    {
      value = std::stof(text, &used);
    }
    catch (const std::logic_error&)
    {
      throw malformed();
    }

    if (used != text.size() || !std::isfinite(value) || value < 0.0f)
    {
      throw malformed();
    }

    return value;
  }

  // A whole number of frames of at least 1
  int parseFrameCount(const std::string& text,
                      const char* flag)
  {
    const auto malformed = [flag] {
      return std::invalid_argument(std::string(flag) + " needs a whole number of frames of at least 1");
    };

    size_t used = 0;
    int frames = 0;

    try
    {
      frames = std::stoi(text, &used);
    }
    catch (const std::logic_error&)
    {
      throw malformed();
    }

    if (used != text.size() || frames < 1)
    {
      throw malformed();
    }

    return frames;
  }

  // Reads --bloom, --bloom-intensity F, --bloom-threshold F and the hidden --bloom-toggle N (flip the first view's
  // bloom every N frames) into the settings; false when argv[i] is another flag
  bool parseBloomFlag(const int argc,
                      char** argv,
                      int& i,
                      vke::BloomSettings& bloom,
                      int& toggleFrames)
  {
    const std::string flag = argv[i];

    if (flag == "--bloom")
    {
      bloom.enabled = true;
    }
    else if (flag == "--bloom-intensity")
    {
      bloom.intensity = parseNonNegative(flagValue(argc, argv, i), "--bloom-intensity");
    }
    else if (flag == "--bloom-threshold")
    {
      bloom.threshold = parseNonNegative(flagValue(argc, argv, i), "--bloom-threshold");
    }
    else if (flag == "--bloom-toggle")
    {
      toggleFrames = parseFrameCount(flagValue(argc, argv, i), "--bloom-toggle");
    }
    else
    {
      return false;
    }

    return true;
  }

  // What the post processing, bloom, temporal anti-aliasing and fog flags set: the views' settings, and every how many
  // frames the first view's bloom, TAA and fog flip (0 = never); and the hidden --orbit-camera, which moves the first
  // view's camera around the scene and spins an object so the velocity buffer has motion to show
  struct PostFlags {
    vke::PostProcessSettings settings;
    int bloomToggleFrames = 0;
    int taaToggleFrames = 0;
    int fogToggleFrames = 0;
    bool orbitCamera = false;
    int fogDetailToggleFrames = 0;
    vke::RenderResolution resolution;
    int resolutionToggleFrames = 0;
    vke::ViewShading shading = vke::ViewShading::deferred;
  };

  // Reads --render-scale F, --render-height N and the hidden --resolution-toggle N (switch the views between that
  // resolution, half the shown size without one, and the shown size every N frames); false when argv[i] is another flag
  bool parseResolutionFlag(const int argc,
                           char** argv,
                           int& i,
                           PostFlags& flags)
  {
    const std::string flag = argv[i];

    if (flag == "--render-scale")
    {
      flags.resolution.scale = parseNonNegative(flagValue(argc, argv, i), "--render-scale");
    }
    else if (flag == "--render-height")
    {
      flags.resolution.targetHeight = static_cast<uint32_t>(parseFrameCount(flagValue(argc, argv, i), "--render-height"));
    }
    else if (flag == "--resolution-toggle")
    {
      flags.resolutionToggleFrames = parseFrameCount(flagValue(argc, argv, i), "--resolution-toggle");
    }
    else
    {
      return false;
    }

    return true;
  }

  // Reads any of the shading, post processing, bloom and motion flags; false when argv[i] is another flag
  bool parsePostFlags(const int argc,
                      char** argv,
                      int& i,
                      PostFlags& flags)
  {
    if (std::string(argv[i]) == "--orbit-camera")
    {
      flags.orbitCamera = true;

      return true;
    }

    if (std::string(argv[i]) == "--taa-toggle")
    {
      flags.taaToggleFrames = parseFrameCount(flagValue(argc, argv, i), "--taa-toggle");

      return true;
    }

    if (std::string(argv[i]) == "--fog-toggle")
    {
      flags.fogToggleFrames = parseFrameCount(flagValue(argc, argv, i), "--fog-toggle");

      return true;
    }

    if (std::string(argv[i]) == "--fog-detail-toggle")
    {
      flags.fogDetailToggleFrames = parseFrameCount(flagValue(argc, argv, i), "--fog-detail-toggle");

      return true;
    }

    return parseResolutionFlag(argc, argv, i, flags)
      || parseShadingFlag(argv[i], flags.shading)
      || parsePostProcessFlag(argc, argv, i, flags.settings)
      || parseBloomFlag(argc, argv, i, flags.settings.bloom, flags.bloomToggleFrames)
      || parseTaaFlag(argc, argv, i, flags.settings.taa)
      || parseFogFlag(argc, argv, i, flags.settings.fog);
  }

  // What --orbit-camera adds to the scene, so the velocity prepass meets every pipeline it draws: a curtain, a textured
  // plane and a fern
  struct MotionProps {
    std::shared_ptr<vke::RenderObject> curtain;
    std::shared_ptr<vke::RenderObject> plane;
    vke::Swordfern fern;
    vke::CurtainParameters curtainParameters;
  };

  // The free-fly camera, or none when --orbit-camera moves the view's camera itself
  std::shared_ptr<vke::Camera> viewCamera(const PostFlags& flags,
                                          const vke::VulkanEngine& renderer)
  {
    return flags.orbitCamera ? nullptr : renderer.getCamera();
  }

  // Empty unless --orbit-camera
  MotionProps createMotionProps(const vke::VulkanEngine& renderer,
                                const PostFlags& flags)
  {
    if (!flags.orbitCamera)
    {
      return {};
    }

    const auto assets = renderer.getAssetManager();
    const auto texture = assets->loadTexture("assets/textures/white.png");
    const auto specularMap = assets->loadTexture("assets/textures/blank_specular.png");
    const auto model = assets->loadModel("assets/models/square.glb");

    MotionProps props;
    props.curtain = assets->loadRenderObject(texture, specularMap, model);
    props.curtain->setPosition({ -12.0f, -8.0f, 6.0f });
    props.curtain->setScale(0.5f);
    props.plane = assets->loadRenderObject(texture, specularMap, model);
    props.plane->setPosition({ 6.0f, -9.0f, -8.0f });
    props.plane->setScale({ 1.0f, 0.2f, 1.0f });
    props.fern.position = { -6.0f, -14.0f, 10.0f };

    return props;
  }

  // With --orbit-camera, moves the first view's camera around the scene and spins the third object, so the camera,
  // the object table's previous models and the foliage's sway all show up in the velocity buffer
  void animateScene(const PostFlags& flags,
                    vke::View& view,
                    const std::vector<std::shared_ptr<vke::RenderObject>>& objects,
                    MotionProps& props,
                    const vke::VulkanEngine& renderer,
                    const int frame)
  {
    if (!flags.orbitCamera)
    {
      return;
    }

    const float angle = 0.012f * static_cast<float>(frame);
    const glm::vec3 position(25.0f * std::cos(angle), -2.0f, 25.0f * std::sin(angle));

    view.setCameraParameters(position, glm::lookAt(position, glm::vec3(0.0f, -8.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f)));

    objects.at(2)->setOrientationEuler({ 0.0f, 0.02f * static_cast<float>(frame), 0.0f });

    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    displayRasterParametersGui(renderer.getRenderingManager(), props.curtainParameters);
    r3d->renderObject(props.curtain, vke::PipelineType::curtain, nullptr, {}, props.curtainParameters);
    r3d->renderObject(props.plane, vke::PipelineType::texturedPlane);
    r3d->renderSwordfern(props.fern);
  }

  // The resolution and the fog's detail, switched every so many frames (0 = never) while frames are in flight
  void toggleQualityEvery(vke::View& view,
                          const PostFlags& flags,
                          const int frame)
  {
    const auto due = [frame](const int toggleFrames) {
      return toggleFrames > 0 && frame != 0 && frame % toggleFrames == 0;
    };

    if (due(flags.resolutionToggleFrames))
    {
      const vke::RenderResolution low = flags.resolution == vke::RenderResolution{}
        ? vke::RenderResolution{ .scale = 0.5f }
        : flags.resolution;

      view.setRenderResolution(view.getRenderResolution() == low ? vke::RenderResolution{} : low);
    }

    if (due(flags.fogDetailToggleFrames))
    {
      vke::PostProcessSettings settings = view.getPostProcessSettings();
      settings.fog.detail = settings.fog.detail == vke::FogDetail::full ? vke::FogDetail::low : vke::FogDetail::full;
      view.setPostProcessSettings(settings);
    }
  }

  // Every toggleFrames frames (0 = never) flips the view's bloom, TAA and fog, which build or retire their images while
  // frames are in flight
  void toggleEffectsEvery(vke::View& view,
                          const PostFlags& flags,
                          const int frame)
  {
    const auto due = [frame](const int toggleFrames) {
      return toggleFrames > 0 && frame != 0 && frame % toggleFrames == 0;
    };

    if (!due(flags.bloomToggleFrames) && !due(flags.taaToggleFrames) && !due(flags.fogToggleFrames))
    {
      return;
    }

    vke::PostProcessSettings settings = view.getPostProcessSettings();

    if (due(flags.bloomToggleFrames))
    {
      settings.bloom.enabled = !settings.bloom.enabled;
    }

    if (due(flags.taaToggleFrames))
    {
      settings.taa.enabled = !settings.taa.enabled;
    }

    if (due(flags.fogToggleFrames))
    {
      settings.fog.enabled = !settings.fog.enabled;
    }

    view.setPostProcessSettings(settings);
  }

  void printMemory(const char* when,
                   const vke::FrameStatistics& statistics)
  {
    constexpr double mebibyte = 1024.0 * 1024.0;

    std::cout << "Memory " << when << " (frame " << statistics.frameNumber << "): device local "
              << static_cast<double>(statistics.memory.deviceLocalUsageBytes) / mebibyte << " MiB, engine "
              << static_cast<double>(statistics.memory.engineUsedBytes) / mebibyte << " MiB" << std::endl;
  }

  // How many frames --check-traced-fog runs without --frames, well past the warm-up of FrameTimes
  constexpr int s_checkFrames = 120;

  // Whether the timed frames held the fog, and shadow maps in raster alone; says why not on stderr
  bool checkShadowSpans(const FrameTimes& times,
                        const bool raster)
  {
    if (!times.saw("Frame") || !times.saw("Fog"))
    {
      std::cerr << "--check-traced-fog: no GPU time of a Fog span was read" << std::endl;
      return false;
    }

    if (times.saw("hadow map") != raster)
    {
      std::cerr << "--check-traced-fog: " << (raster ? "a rasterized frame drew no shadow map"
                                                     : "a ray traced frame drew shadow maps") << std::endl;
      return false;
    }

    return true;
  }

  // What every flag sets
  struct Options {
    PostFlags post;
    bool raster = false;
    bool secondView = false;
    // Hidden: 0 runs until the window closes, N prints the GPU times after N frames and exits
    int frames = 0;
    // Exit with a failure unless the frames drew shadow maps in raster and none ray traced, with fog on
    bool checkTracedFog = false;
    float lightRange = 0.0f;
    bool sun = false;
    int cascades = 0;
    float shadowDistance = 0.0f;
    vke::ShadowBias shadowBias;
    float shadowFilterRadius = vke::s_defaultShadowFilterRadius;
    glm::vec3 sunDirection { 0.4f, -1.0f, 0.3f };
    MultisamplingFlags multisampling;
    vke::ShadowQuality shadowQuality;
    vke::LightingDetail lightingDetail = vke::LightingDetail::full;
    bool secondViewUnshadowed = false;
    int qualityToggleFrames = 0;
  };

  int parseCascadeCount(const std::string& text)
  {
    const int cascades = std::stoi(text);

    if (cascades < 1 || cascades > 4)
    {
      throw std::invalid_argument("--cascades must be from 1 to 4");
    }

    return cascades;
  }

  float parseShadowDistance(const std::string& text)
  {
    const float distance = std::stof(text);

    if (!(distance > 0.0f))
    {
      throw std::invalid_argument("--shadow-distance must be greater than 0");
    }

    return distance;
  }

  // Reads --sun, --raster, --second-view or --check-traced-fog; false when flag is another one
  bool parseSwitchFlag(const std::string& flag,
                       Options& options)
  {
    if (flag == "--sun")
    {
      options.sun = true;
    }
    else if (flag == "--raster")
    {
      options.raster = true;
    }
    else if (flag == "--check-traced-fog")
    {
      options.checkTracedFog = true;
    }
    else if (flag == "--second-view")
    {
      options.secondView = true;
    }
    else if (flag == "--second-view-unshadowed")
    {
      options.secondView = true;
      options.secondViewUnshadowed = true;
    }
    else
    {
      return false;
    }

    return true;
  }

  // Reads the light and shadow flags that take a value; anything else is ignored
  void parseLightFlag(const int argc,
                      char** argv,
                      int& i,
                      Options& options)
  {
    const std::string flag = argv[i];

    if (flag == "--light-range")
    {
      options.lightRange = std::stof(flagValue(argc, argv, i));
    }
    else if (flag == "--cascades")
    {
      options.cascades = parseCascadeCount(flagValue(argc, argv, i));
    }
    else if (flag == "--shadow-distance")
    {
      options.shadowDistance = parseShadowDistance(flagValue(argc, argv, i));
    }
    else if (flag == "--shadow-bias")
    {
      options.shadowBias = parseShadowBias(flagValue(argc, argv, i));
    }
    else if (flag == "--shadow-filter")
    {
      options.shadowFilterRadius = parseShadowFilterRadius(flagValue(argc, argv, i));
    }
    else if (flag == "--sun-elevation")
    {
      options.sunDirection = parseSunDirection(flagValue(argc, argv, i));
    }
    else if (flag == "--frames")
    {
      options.frames = parseFrameCount(flagValue(argc, argv, i), "--frames");
    }
    else if (flag == "--shadow-quality-toggle")
    {
      options.qualityToggleFrames = parseFrameCount(flagValue(argc, argv, i), "--shadow-quality-toggle");
    }
  }

  // --light-range R gives every light that range (0 = none); --sun adds a directional light, whose cascade count and
  // shadow distance --cascades N (1 to 4) and --shadow-distance D set (0 keeps the light's default) and whose angle
  // above the horizon --sun-elevation DEG (up to 90) sets; --shadow-bias C,S,N sets every light's shadow bias;
  // --shadow-filter R sets the radius, in shadow map texels, of every light's shadow filter (0 = one sample);
  // --raster turns ray tracing off; --second-view adds a view far from the first, with a camera of its own, that
  // looks at a pillar whose sun shadow only that view's cascades reach; --tonemap clamp|reinhard|aces|neutral picks
  // the views' tonemapping operator, --exposure EV their exposure (the compensation with --auto-exposure) and
  // --auto-exposure measures the scene to set it; --render-scale F and --render-height N lower the resolution the
  // views are rendered at, and --fog-detail low|full picks the fog's froxel grid; --bloom turns the views' bloom
  // on, --bloom-intensity F and --bloom-threshold F set it; --taa*, --fog* set TAA and fog; --debug-view NAME (velocity,
  // gbufferNormal...) shows a buffer; --forward shades the views forward; --shadow-size N, --max-cascades N,
  // --shadow-samples 1|4|16 and --min-caster-texels F set the shadow quality, --no-specular leaves the highlights out,
  // --second-view-unshadowed turns the second view's directional shadows off, --frames N runs N frames, prints GPU
  // times and memory and exits, and the hidden --shadow-quality-toggle N switches between the quality asked for and the
  // lowest every N frames, printing the memory around each switch; --check-traced-fog turns the fog on, runs 120 frames
  // (or --frames N) and fails unless the fog was timed and no shadow map was drawn, or with --raster unless one was;
  // without --raster it needs a GPU with ray tracing
  Options parseOptions(const int argc,
                       char** argv)
  {
    Options options;

    for (int i = 1; i < argc; i++)
    {
      if (!parseMultisamplingFlag(argc, argv, i, options.multisampling) &&
          !parsePostFlags(argc, argv, i, options.post) && !parseSwitchFlag(argv[i], options) &&
          !parseShadowQualityFlag(argc, argv, i, options.shadowQuality, options.lightingDetail))
      {
        parseLightFlag(argc, argv, i, options);
      }
    }

    if (options.checkTracedFog)
    {
      options.post.settings.fog.enabled = true;
      options.frames = options.frames != 0 ? options.frames : s_checkFrames;
    }

    return options;
  }

  vke::EngineConfig createEngineConfig(const Options& options)
  {
    const vke::EngineConfig engineConfig {
      .window {
        .width = 800,
        .height = 600,
        .title = "Shadows",
        .closeOnEscape = true
      },
      .camera {
        .position = { 0.0f, 0.0f, -5.0f }
      },
      .rendering {
        .rayTracingEnabled = !options.raster,
        .shadowQuality = options.shadowQuality,
        .lightingDetail = options.lightingDetail,
        .multisampling = options.multisampling.choice
      }
    };

    return testConfig(engineConfig);
  }

  struct Views {
    std::shared_ptr<vke::View> scene;
    // None without --second-view
    std::shared_ptr<vke::View> second;
  };

  Views createViews(const vke::VulkanEngine& renderer,
                    const Options& options)
  {
    Views views;

    views.scene = renderer.getRenderingManager()->createView(testView({
      .name = "Scene View",
      .camera = viewCamera(options.post, renderer),
      .shading = options.post.shading,
      .postProcess = options.post.settings,
      .resolution = options.post.resolution
    }));

    // A camera of its own, 190 units from the first view's, looking along +z at the pillar of setupScene
    if (options.secondView)
    {
      const auto camera = std::make_shared<vke::Camera>(vke::EngineConfig::Camera{ .position = { 153.0f, -6.0f, 108.0f } });

      views.second = renderer.getRenderingManager()->createView(testView(
        { .name = "Second View", .camera = camera, .directionalShadows = !options.secondViewUnshadowed,
          .shading = options.post.shading, .postProcess = options.post.settings,
          .resolution = options.post.resolution }));

      // Half the window, so the view is wide enough to show the pillar and its shadow
      renderer.getImGuiInstance()->setRightDockPercent(0.5f);
    }

    return views;
  }

  // Every qualityToggleFrames frames switches between the shadows and highlights asked for and the lowest, with no
  // directional shadows in the last view, and prints the memory just
  // before, just after and ten frames on
  void toggleShadowQualityEvery(const vke::VulkanEngine& renderer,
                                const Options& options,
                                const int frame)
  {
    const int every = options.qualityToggleFrames;

    if (every == 0 || frame == 0)
    {
      return;
    }

    const auto& statistics = renderer.getRenderingManager()->getProfiler()->getFrameStatistics();

    if (frame % every == 0)
    {
      const vke::ShadowQuality lowest { 256, 256, 256, 1, 1, 0.0f };
      const bool lower = (frame / every) % 2 == 1;

      printMemory(lower ? "before lowering" : "before raising", statistics);
      renderer.getLightingManager()->setShadowQuality(lower ? lowest : options.shadowQuality);
      renderer.getLightingManager()->setLightingDetail(lower ? vke::LightingDetail::noSpecular : options.lightingDetail);
      renderer.getRenderingManager()->getViews().back()->setDirectionalShadows(!lower && !options.secondViewUnshadowed);
    }
    else if (frame > every && (frame % every == 1 || frame % every == 10))
    {
      printMemory(frame % every == 1 ? "1 frame after" : "10 frames after", statistics);
    }
  }

  // Until the window is closed, or for the frames asked for; returns the exit code
  int runFrames(vke::VulkanEngine& renderer,
                vke::View& sceneView,
                const Options& options,
                const std::vector<std::shared_ptr<vke::RenderObject>>& objects,
                const std::vector<std::shared_ptr<vke::Light>>& lights,
                MotionProps& motionProps)
  {
    const auto gui = renderer.getImGuiInstance();
    const auto renderingManager = renderer.getRenderingManager();
    int frame = 0;
    FrameTimes times;

    while (renderer.isActive() && (options.frames == 0 || frame < options.frames))
    {
      toggleMultisampling(*renderingManager, options.multisampling, static_cast<uint32_t>(frame));

      // A window docks once the dockspace has its first layout
      if (options.secondView && frame == 2)
      {
        gui->dockRight("Second View");
      }

      animateScene(options.post, sceneView, objects, motionProps, renderer, frame);

      toggleQualityEvery(sceneView, options.post, frame);

      toggleShadowQualityEvery(renderer, options, frame);
      toggleEffectsEvery(sceneView, options.post, frame++);

      renderScene(renderer, gui, objects, lights);

      times.record(renderer);
    }

    if (options.frames != 0)
    {
      times.print();
    }

    return !options.checkTracedFog || checkShadowSpans(times, options.raster) ? EXIT_SUCCESS : EXIT_FAILURE;
  }

} // namespace

int main(int argc,
         char** argv)
{
  takeSharedFlags(argc, argv);

  try
  {
    const Options options = parseOptions(argc, argv);

    vke::VulkanEngine renderer(createEngineConfig(options));

    if (options.checkTracedFog && !options.raster && !renderer.getGpuCapabilities().rayTracing)
    {
      std::cerr << "--check-traced-fog: this GPU has no ray tracing; only --raster can be checked" << std::endl;
      return EXIT_FAILURE;
    }

    const Views views = createViews(renderer, options);

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    std::vector<std::shared_ptr<vke::RenderObject>> objects;
    std::vector<std::shared_ptr<vke::Light>> lights;
    setupScene(renderer, objects, lights, options.lightRange, options.sun, options.cascades, options.shadowDistance,
               options.shadowBias, options.shadowFilterRadius, options.sunDirection, options.secondView);

    MotionProps motionProps = createMotionProps(renderer, options.post);

    return runFrames(renderer, *views.scene, options, objects, lights, motionProps);
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }
}

void setupScene(const vke::VulkanEngine& renderer,
                std::vector<std::shared_ptr<vke::RenderObject>>& objects,
                std::vector<std::shared_ptr<vke::Light>>& lights,
                const float lightRange,
                const bool sun,
                const int cascades,
                const float shadowDistance,
                const vke::ShadowBias& shadowBias,
                const float shadowFilterRadius,
                const glm::vec3& sunDirection,
                const bool secondView)
{
  const auto texture = renderer.getAssetManager()->loadTexture("assets/textures/white.png");
  const auto specularMap = renderer.getAssetManager()->loadTexture("assets/textures/blank_specular.png");
  const auto model = renderer.getAssetManager()->loadModel("assets/models/square.glb");

  const auto object1 = renderer.getAssetManager()->loadRenderObject(texture, specularMap, model);
  object1->setPosition({ 0, -5, 0 });
  objects.push_back(object1);

  const auto object2 = renderer.getAssetManager()->loadRenderObject(texture, specularMap, model);
  object2->setPosition({ -5, -10, 0 });
  objects.push_back(object2);

  const auto object3 = renderer.getAssetManager()->loadRenderObject(texture, specularMap, model);
  object3->setPosition({ 10, 0, 15 });
  objects.push_back(object3);

  // Reaches well past 100 units from the lights, where rasterized shadows used to stop
  const auto ground = renderer.getAssetManager()->loadRenderObject(texture, specularMap, model);
  ground->setPosition({ 0, -15, 0 });
  ground->setScale({ 20.0f, 1.0f, 20.0f }); // 400 x 2 x 400
  objects.push_back(ground);

  if (secondView)
  {
    // A pillar (6 x 8 x 6) standing on the ground near its far corner, well past the first view's shadow distance
    const auto pillar = renderer.getAssetManager()->loadRenderObject(texture, specularMap, model);
    pillar->setPosition({ 150, -10, 130 });
    pillar->setScale({ 0.3f, 4.0f, 0.3f });
    objects.push_back(pillar);
  }

  lights.push_back(renderer.getLightingManager()->createSpotLight({0, -3.5f, 0}, {1.0f, 1.0f, 1.0f}, 0.001f, 0.2f, 0.5f));

  lights.push_back(renderer.getLightingManager()->createSpotLight({5.0f, 3.5f, 5.0f}, {1.0f, 1.0f, 0.15f}, 0, 0.58f, 1.05f));

  lights.push_back(renderer.getLightingManager()->createPointLight({-5.0f, -3.5f, -5.0f}, {0.6f, 0.8f, 1.0f}, 0, 0.33f, 0.96f));

  lights.push_back(renderer.getLightingManager()->createPointLight({5.0f, -3.5f, -5.0f}, {0, 1.0f, 0}, 0, 0.56f, 1.26f));

  lights.push_back(renderer.getLightingManager()->createPointLight({-5.0f, -3.5f, 5.0f}, {1.0f, 0.62f, 1.0f}, 0, 0.57f, 1.26f));

  if (lightRange != 0.0f)
  {
    for (const auto& light : lights)
    {
      light->setRange(lightRange);
    }
  }

  if (sun)
  {
    // Travels down (-y is toward the floor here) and slants toward +x and +z. It has no range, so it is added after the
    // range above. Its cascades follow the camera out to the shadow distance.
    const auto sunLight = renderer.getLightingManager()->createDirectionalLight(
      sunDirection, { 1.0f, 1.0f, 0.95f }, 0.0f, 0.41f, 0.24f);
    const auto directionalLight = std::dynamic_pointer_cast<vke::DirectionalLight>(sunLight);

    if (cascades != 0)
    {
      directionalLight->setCascadeCount(static_cast<uint32_t>(cascades));
    }

    if (shadowDistance != 0.0f)
    {
      directionalLight->setShadowDistance(shadowDistance);
    }

    lights.push_back(sunLight);
  }

  for (const auto& light : lights)
  {
    light->setShadowBias(shadowBias);
    light->setShadowFilterRadius(shadowFilterRadius);
  }
}

void renderScene(vke::VulkanEngine& renderer,
                 const std::shared_ptr<vke::ImGuiInstance>& gui,
                 const std::vector<std::shared_ptr<vke::RenderObject>>& objects,
                 const std::vector<std::shared_ptr<vke::Light>>& lights)
{
  const auto r3d = renderer.getRenderingManager()->getRenderer3D();

  displayGui(gui, lights, objects, renderer.getRenderingManager(), renderer.getGpuCapabilities());

  // Render Objects
  for (auto& object : objects)
  {
    r3d->renderObject(object, vke::PipelineType::object);
  }

  for (const auto& light : lights)
  {
    renderer.getLightingManager()->renderLight(light);
  }

  // Render Frame
  renderer.render();
}