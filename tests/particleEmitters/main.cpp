#include "../common/gui.h"
#include "../common/testConfig.h"
#include <source/components/lighting/LightingManager.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/particleSystems/ParticleSystem.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/camera/Camera.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/renderingManager/View.h>
#include <source/VulkanEngine.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef _MSC_VER
#include <crtdbg.h>
#endif

namespace {

  struct Options {
    bool raster = false;
    bool sort = true;
    // Hidden: flip particle sorting every so many frames (0 = never)
    uint32_t sortToggleFrames = 0;
    // A second view, docked at the bottom, whose camera sees the systems from another place
    bool secondView = false;
    // 0 runs until the window closes; N runs the scripted check for at most N frames
    uint32_t frames = 0;
    // (emitter, preset) pairs applied at startup
    std::vector<std::pair<uint32_t, uint32_t>> presets;
  };

  constexpr const char* USAGE =
    "Usage: particleEmitters [--raster] [--no-sort] [--second-view] [--frames N] [--preset EMITTER PRESET]...\n";

  // A whole non-negative number
  bool parseNumber(const char* text,
                   uint32_t& value)
  {
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(text, &end, 10);

    value = static_cast<uint32_t>(parsed);

    return end != text && *end == '\0';
  }

  // The option at argv[i] and its values, advancing i past them; false when it is not one or is malformed
  bool parseOption(const int argc,
                   char** argv,
                   int& i,
                   Options& options)
  {
    if (std::strcmp(argv[i], "--raster") == 0)
    {
      options.raster = true;

      return true;
    }

    if (std::strcmp(argv[i], "--no-sort") == 0)
    {
      options.sort = false;

      return true;
    }

    if (std::strcmp(argv[i], "--sort-toggle") == 0 && i + 1 < argc)
    {
      return parseNumber(argv[++i], options.sortToggleFrames);
    }

    if (std::strcmp(argv[i], "--second-view") == 0)
    {
      options.secondView = true;

      return true;
    }

    if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
    {
      return parseNumber(argv[++i], options.frames);
    }

    if (std::strcmp(argv[i], "--preset") == 0 && i + 2 < argc)
    {
      std::pair<uint32_t, uint32_t> choice;
      const bool parsed = parseNumber(argv[i + 1], choice.first) && parseNumber(argv[i + 2], choice.second);

      i += 2;
      options.presets.push_back(choice);

      return parsed;
    }

    return false;
  }

  // --raster starts with ray tracing off; --frames N runs the scripted check (fixed 1/60 s steps, no input needed) and
  // exits non-zero when a check fails; --preset E P starts emitter E on its preset P (both counted from 0). Returns
  // false on an argument it doesn't know.
  bool parseArguments(const int argc,
                      char** argv,
                      Options& options)
  {
    for (int i = 1; i < argc; ++i)
    {
      if (!parseOption(argc, argv, i, options))
      {
        std::cerr << USAGE;

        return false;
      }
    }

    return true;
  }

  using Description = vke::ParticleEmitterDescription;

  Description fountain()
  {
    Description d;
    d.maxParticles = 4000;
    d.rate = 200.0f;
    d.shape.type = vke::ParticleEmitterShape::cone;
    d.shape.radius = 0.1f;
    d.shape.coneAngle = 0.25f;
    d.lifetime = { 1.5f, 2.0f };
    d.speed = { 6.0f, 8.0f };
    d.size = { 0.08f, 0.14f };
    d.gravityMultiplier = 1.0f;
    d.colorOverLife = { { 0.0f, { 0.8f, 0.9f, 1.0f, 0.9f } }, { 1.0f, { 0.3f, 0.5f, 1.0f, 0.0f } } };
    d.sizeOverLife = { { 0.0f, 0.6f }, { 1.0f, 1.6f } };

    return d;
  }

  // The same fountain, pushed sideways: the same capacity, so the particles in the air keep going
  Description windyFountain()
  {
    Description d = fountain();
    d.constantForce = { 2.0f, 0.0f, 0.0f };

    return d;
  }

  // More, smaller particles: a different capacity, so the system reallocates and starts over
  Description denseFountain()
  {
    Description d = fountain();
    d.maxParticles = 20000;
    d.rate = 1500.0f;
    d.shape.coneAngle = 0.35f;
    d.size = { 0.03f, 0.06f };

    return d;
  }

  // Flat rings that rise, grow and fade
  Description ripples()
  {
    Description d = fountain();
    d.facing = vke::ParticleFacing::horizontal;
    d.rate = 10.0f;
    // A small box emits straight up: the rings rise slowly off the ground as they grow
    d.shape.type = vke::ParticleEmitterShape::box;
    d.shape.boxSize = glm::vec3 { 0.05f };
    d.lifetime = { 1.5f, 2.0f };
    d.speed = { 0.8f, 1.0f };
    d.size = { 0.8f, 0.8f };
    d.gravityMultiplier = 0.0f;
    d.colorOverLife = { { 0.0f, { 0.7f, 0.85f, 1.0f, 0.8f } }, { 1.0f, { 0.7f, 0.85f, 1.0f, 0.0f } } };
    d.sizeOverLife = { { 0.0f, 0.1f }, { 1.0f, 2.5f } };

    return d;
  }

  Description sparks()
  {
    Description d;
    d.maxParticles = 2000;
    d.duration = 2.0f;
    d.rate = 0.0f;
    d.bursts = { { 0.0f, 150 }, { 1.0f, 80 } };
    d.shape.type = vke::ParticleEmitterShape::sphere;
    d.shape.radius = 0.1f;
    d.shape.surfaceOnly = true;
    d.lifetime = { 0.6f, 1.2f };
    d.speed = { 2.5f, 4.5f };
    d.size = { 0.1f, 0.18f };
    d.drag = 2.0f;
    d.gravityMultiplier = 0.3f;
    d.blend = vke::ParticleBlend::additive;
    d.colorOverLife = {
      { 0.0f, { 1.0f, 0.6f, 0.2f, 1.0f } }, { 0.5f, { 1.0f, 0.25f, 0.05f, 0.8f } }, { 1.0f, { 0.6f, 0.05f, 0.0f, 0.0f } }
    };

    return d;
  }

  // Embers rising from a point, already running when it starts
  Description embers()
  {
    Description d = sparks();
    d.bursts.clear();
    d.rate = 40.0f;
    d.prewarm = true;
    d.shape.type = vke::ParticleEmitterShape::point;
    d.lifetime = { 1.5f, 2.5f };
    d.speed = { 0.2f, 0.6f };
    d.drag = 0.5f;
    d.gravityMultiplier = -0.05f;

    return d;
  }

  // More sparks in bigger bursts: a different capacity, so the system reallocates and starts over
  Description bigSparks()
  {
    Description d = sparks();
    d.maxParticles = 8000;
    d.bursts = { { 0.0f, 600 }, { 1.0f, 300 } };
    d.lifetime = { 1.0f, 2.0f };
    d.speed = { 4.0f, 8.0f };

    return d;
  }

  // Sparks drawn as streaks along their motion
  Description streaks()
  {
    Description d = sparks();
    d.facing = vke::ParticleFacing::velocity;
    d.velocityStretch = 0.08f;
    d.size = { 0.02f, 0.04f };

    return d;
  }

  // A flame of camera-facing sprites that sample a 4x4 flipbook (frameRate 0: over the particle's life); without the
  // texture they are soft round sprites
  Description fire(const std::shared_ptr<vke::Texture2D>& texture,
                   const float frameRate)
  {
    Description d;
    d.maxParticles = 400;
    d.rate = 60.0f;
    d.shape.type = vke::ParticleEmitterShape::cone;
    d.shape.radius = 0.15f;
    d.shape.coneAngle = 0.15f;
    d.lifetime = { 1.0f, 1.5f };
    d.speed = { 0.8f, 1.4f };
    d.size = { 0.7f, 1.0f };
    d.colorOverLife = { { 0.0f, glm::vec4 { 1.0f } }, { 1.0f, { 1.0f, 1.0f, 1.0f, 0.0f } } };
    d.texture = texture;
    d.flipbook = { .rows = 4, .columns = 4, .frameRate = frameRate };

    return d;
  }

  struct Preset {
    const char* name;
    std::function<Description()> make;
  };

  struct Emitter {
    const char* name = "";
    std::shared_ptr<vke::ParticleSystem> system;
    glm::vec3 position { 0.0f };
    std::vector<Preset> presets;
    size_t preset = 0;
    bool paused = false;
    float timeScale = 1.0f;
  };

  Emitter createEmitter(const vke::VulkanEngine& renderer,
                        const char* name,
                        const glm::vec3& position,
                        std::vector<Preset> presets)
  {
    Emitter emitter;
    emitter.name = name;
    emitter.position = position;
    emitter.presets = std::move(presets);
    emitter.system = renderer.getAssetManager()->createParticleSystem(emitter.presets.front().make(), 7);

    return emitter;
  }

  void applyPreset(Emitter& emitter,
                   const size_t preset)
  {
    emitter.preset = preset;
    emitter.system->setDescription(emitter.presets[preset].make());
  }

  void displayPresetCombo(Emitter& emitter)
  {
    if (!ImGui::BeginCombo("Preset", emitter.presets[emitter.preset].name))
    {
      return;
    }

    for (size_t i = 0; i < emitter.presets.size(); ++i)
    {
      if (ImGui::Selectable(emitter.presets[i].name, i == emitter.preset))
      {
        applyPreset(emitter, i);
      }
    }

    ImGui::EndCombo();
  }

  // Above each system (the camera looks down +z, so the first, at -x, is on the right; the third is in the middle)
  void placeEmitterWindow(const size_t index)
  {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float x = index == 0   ? viewport->WorkPos.x + viewport->WorkSize.x - 300.0f
                    : index == 1 ? viewport->WorkPos.x + 20.0f
                                 : viewport->WorkPos.x + viewport->WorkSize.x * 0.5f - 140.0f;
    ImGui::SetNextWindowPos({ x, viewport->WorkPos.y + 40.0f }, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({ 280.0f, 0.0f }, ImGuiCond_FirstUseEver);
  }

  void displayEmitterGui(Emitter& emitter,
                         const size_t index)
  {
    const auto& system = emitter.system;

    placeEmitterWindow(index);
    ImGui::Begin(emitter.name);

    if (ImGui::Button("Play"))
    {
      system->play();
    }

    ImGui::SameLine();

    if (ImGui::Button("Stop"))
    {
      system->stop();
    }

    ImGui::SameLine();

    if (ImGui::Button("Restart"))
    {
      system->restart();
    }

    ImGui::Checkbox("Paused", &emitter.paused);
    ImGui::SliderFloat("Time scale", &emitter.timeScale, 0.0f, 3.0f);

    displayPresetCombo(emitter);

    bool looping = system->getDescription().looping;

    if (ImGui::Checkbox("Looping", &looping))
    {
      Description description = system->getDescription();
      description.looping = looping;
      system->setDescription(description);
    }

    ImGui::Text("Time %.2f s, alive %u of %u", system->getTime(), system->getAliveCount(), system->getCapacity());
    ImGui::Text("Playing: %s, finished: %s", system->isPlaying() ? "yes" : "no", system->isFinished() ? "yes" : "no");

    ImGui::End();
  }

  // The scripted check: each step runs at its frame and records a result
  struct Script {
    int failures = 0;
    uint32_t pausedAlive[2] {};
    uint32_t aliveBeforeRestart = 0;
    bool finished = false;
  };

  void expect(Script& script,
              const bool condition,
              const char* what)
  {
    std::cout << (condition ? "PASS: " : "FAIL: ") << what << std::endl;

    script.failures += condition ? 0 : 1;
  }

  void scriptPause(Script& script,
                   std::vector<Emitter>& emitters,
                   const uint32_t frame)
  {
    if (frame == 61 || frame == 91)
    {
      for (auto& emitter : emitters)
      {
        emitter.paused = frame == 61;
      }
    }

    if (frame == 66)
    {
      script.pausedAlive[0] = emitters[0].system->getAliveCount();
      script.pausedAlive[1] = emitters[1].system->getAliveCount();
    }

    if (frame == 90)
    {
      expect(script, emitters[0].system->getAliveCount() == script.pausedAlive[0] &&
                     emitters[1].system->getAliveCount() == script.pausedAlive[1],
             "a paused system keeps its particles still (alive counts equal 5 and 30 frames into the pause)");
    }
  }

  void scriptRestartAndRealloc(Script& script,
                               std::vector<Emitter>& emitters,
                               const uint32_t frame)
  {
    if (frame == 92)
    {
      script.aliveBeforeRestart = emitters[0].system->getAliveCount();

      emitters[0].system->restart();

      expect(script, emitters[0].system->getAliveCount() == 0, "the Fountain reads 0 alive right after a restart");
    }

    // Read back from the GPU by now: only the few particles spawned since, not the ones from before the restart
    if (frame == 100)
    {
      const uint32_t alive = emitters[0].system->getAliveCount();

      expect(script, script.aliveBeforeRestart > 100 && alive < script.aliveBeforeRestart / 4,
             "the restart cleared the Fountain's particles on the GPU");
    }

    if (frame == 122)
    {
      expect(script, emitters[0].system->getAliveCount() > 0, "the Fountain is alive again 30 frames after a restart");
    }

    if (frame == 123)
    {
      applyPreset(emitters[1], 2);

      expect(script, emitters[1].system->getCapacity() == 8000 && emitters[1].system->getAliveCount() == 0,
             "switching the Sparks to a bigger capacity reallocates and clears");
    }

    if (frame == 183)
    {
      expect(script, emitters[1].system->getAliveCount() > 0, "the Sparks are alive again 60 frames after the switch");
    }
  }

  // The velocity and horizontal facings: Sparks become Streaks (reallocating, as the Big sparks differ in capacity)
  // and the Fountain becomes Ripples, so both facings draw under the validation layer
  void scriptFacings(Script& script,
                     std::vector<Emitter>& emitters,
                     const uint32_t frame)
  {
    if (frame == 190)
    {
      applyPreset(emitters[1], 3);
      applyPreset(emitters[0], 3);

      expect(script, emitters[1].system->getDescription().facing == vke::ParticleFacing::velocity &&
                     emitters[0].system->getDescription().facing == vke::ParticleFacing::horizontal,
             "the Streaks and Ripples presets switch the facings");
    }

    if (frame == 220)
    {
      expect(script, emitters[1].system->getAliveCount() > 0 && emitters[0].system->getAliveCount() > 0,
             "the Streaks and Ripples are alive 30 frames after the switch");

      script.finished = true;
    }
  }

  // The Fire emitter drops its texture and takes it back at another frame rate, so setDescription changing and
  // clearing the texture runs under the validation layer
  void scriptFire(Script& script,
                  std::vector<Emitter>& emitters,
                  const uint32_t frame)
  {
    const auto& system = emitters[2].system;

    if (frame == 60)
    {
      expect(script, system->getAliveCount() > 0 && system->getDescription().texture != nullptr,
             "the Fire has live particles and a flipbook texture after 60 frames");
    }

    if (frame == 130)
    {
      applyPreset(emitters[2], 2);

      expect(script, system->getDescription().texture == nullptr, "the Fire's soft sprites preset clears the texture");
    }

    if (frame == 150)
    {
      applyPreset(emitters[2], 1);
    }

    if (frame == 183)
    {
      expect(script, system->getAliveCount() > 0 && system->getDescription().texture != nullptr &&
                     system->getDescription().flipbook.frameRate == 12.0f,
             "the Fire is alive with its texture back at 12 fps");
    }
  }

  void runScript(Script& script,
                 std::vector<Emitter>& emitters,
                 const uint32_t frame)
  {
    if (frame == 60)
    {
      expect(script, emitters[0].system->getAliveCount() > 0 && emitters[1].system->getAliveCount() > 0,
             "both systems have live particles after 60 frames");
    }

    scriptPause(script, emitters, frame);
    scriptFire(script, emitters, frame);
    scriptRestartAndRealloc(script, emitters, frame);
    scriptFacings(script, emitters, frame);
  }

  std::vector<std::shared_ptr<vke::Light>> createLights(const vke::VulkanEngine& renderer)
  {
    const auto lightingManager = renderer.getLightingManager();

    return {
      lightingManager->createPointLight({ 0, 4.0f, 0 }, { 1.0f, 1.0f, 1.0f }, 0.003f, 0.32f, 0.15f),
      lightingManager->createPointLight({ 0, 2.0f, -4.0f }, { 1.0f, 0.9f, 0.8f }, 0, 0.37f, 0.1f)
    };
  }

  // Advances every emitter by dt of the application's clock, scaled and paused per emitter
  void advanceEmitters(std::vector<Emitter>& emitters,
                       const float dt)
  {
    for (auto& emitter : emitters)
    {
      emitter.system->advance(emitter.paused ? 0.0f : dt * emitter.timeScale);
    }
  }

  struct Scene {
    std::shared_ptr<vke::RenderObject> ground;
    std::vector<std::shared_ptr<vke::Light>> lights;
    std::vector<Emitter> emitters;
  };

  Scene createScene(const vke::VulkanEngine& renderer)
  {
    const auto assets = renderer.getAssetManager();
    const auto texture = assets->loadTexture("assets/textures/white.png");
    const auto specularMap = assets->loadTexture("assets/textures/blank_specular.png");

    const auto flipbook = assets->loadTexture("assets/textures/particle_flipbook.png", false);

    Scene scene;
    scene.ground = assets->loadRenderObject(texture, specularMap, assets->loadModel("assets/models/square.glb"));
    scene.lights = createLights(renderer);

    scene.emitters.push_back(createEmitter(renderer, "Fountain", { -3.0f, 0.1f, 0.0f },
                                           { { "Fountain", fountain }, { "Windy", windyFountain }, { "Dense", denseFountain }, { "Ripples", ripples } }));
    scene.emitters.push_back(createEmitter(renderer, "Sparks", { 3.0f, 1.0f, 0.0f },
                                           { { "Sparks", sparks }, { "Embers", embers }, { "Big sparks", bigSparks }, { "Streaks", streaks } }));
    scene.emitters.push_back(createEmitter(renderer, "Fire", { 0.0f, 0.1f, 0.0f },
                                           { { "Flipbook over life", [flipbook] { return fire(flipbook, 0.0f); } },
                                             { "Flipbook at 12 fps", [flipbook] { return fire(flipbook, 12.0f); } },
                                             { "Soft sprites", [] { return fire(nullptr, 0.0f); } } }));

    return scene;
  }

  // Switches the emitters the command line named; throws std::out_of_range for an index that is not there
  void applyStartupPresets(Scene& scene,
                           const Options& options)
  {
    for (const auto& [emitter, preset] : options.presets)
    {
      if (emitter >= scene.emitters.size() || preset >= scene.emitters[emitter].presets.size())
      {
        throw std::out_of_range("--preset " + std::to_string(emitter) + " " + std::to_string(preset) +
                                " names no emitter and preset");
      }

      applyPreset(scene.emitters[emitter], preset);
    }
  }

  // Submits the frame's scene and renders it
  void submitScene(vke::VulkanEngine& renderer,
                   const Scene& scene)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    r3d->renderObject(scene.ground, vke::PipelineType::object);

    for (const auto& emitter : scene.emitters)
    {
      r3d->renderParticleSystem(emitter.system, glm::translate(glm::mat4(1.0f), emitter.position));
    }

    for (const auto& light : scene.lights)
    {
      renderer.getLightingManager()->renderLight(light);
    }

    renderer.render();
  }

  vke::EngineConfig createEngineConfig(const Options& options)
  {
    return {
      .window {
        .width = 800,
        .height = 600,
        .title = "Particle Emitters",
        .closeOnEscape = true
      },
      .camera {
        .position = { 0.0f, 1.8f, -8.0f }
      },
      .rendering {
        .rayTracingEnabled = !options.raster,
        .sortParticles = options.sort
      }
    };
  }

  // Nearer the Fountain and above the main camera, so each view sorts the same particles into its own order
  std::shared_ptr<vke::View> createSecondView(const vke::VulkanEngine& renderer,
                                              const Options& options)
  {
    if (!options.secondView)
    {
      return nullptr;
    }

    const auto camera = std::make_shared<vke::Camera>(vke::EngineConfig::Camera { .position = { -3.0f, 2.5f, -6.0f } });

    return renderer.getRenderingManager()->createView(testView({ .name = "Second View", .camera = camera }));
  }

  // A window docks once the dockspace has its first layout
  void dockSecondView(const vke::VulkanEngine& renderer,
                      const std::shared_ptr<vke::View>& view,
                      const uint32_t frame)
  {
    if (view && frame == 2)
    {
      renderer.getImGuiInstance()->dockBottom("Second View");
    }
  }

  // Returns the number of failures
  int runApp(const Options& options)
  {
    vke::VulkanEngine renderer(testConfig(createEngineConfig(options)));

    const auto sceneView = renderer.getRenderingManager()->createView(testView({ .name = "Scene View", .camera = renderer.getCamera() }));
    const auto secondView = createSecondView(renderer, options);
    const auto gui = renderer.getImGuiInstance();

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    Scene scene = createScene(renderer);

    applyStartupPresets(scene, options);

    const bool scripted = options.frames != 0;
    Script script;
    auto previous = std::chrono::steady_clock::now();

    for (uint32_t frame = 0; renderer.isActive() && (!scripted || (frame < options.frames && !script.finished)); ++frame)
    {
      const auto now = std::chrono::steady_clock::now();
      const float dt = scripted ? 1.0f / 60.0f : std::chrono::duration<float>(now - previous).count();
      previous = now;

      dockSecondView(renderer, secondView, frame);

      displayGui(gui, scene.lights, { scene.ground }, renderer.getRenderingManager(), renderer.getGpuCapabilities());

      for (size_t i = 0; i < scene.emitters.size(); ++i)
      {
        displayEmitterGui(scene.emitters[i], i);
      }

      if (scripted)
      {
        runScript(script, scene.emitters, frame);
      }

      if (options.sortToggleFrames != 0 && frame != 0 && frame % options.sortToggleFrames == 0)
      {
        const auto rendering = renderer.getRenderingManager();
        rendering->setParticleSorting(!rendering->isParticleSortingEnabled());
      }

      advanceEmitters(scene.emitters, dt);

      submitScene(renderer, scene);
    }

    if (scripted && !script.finished)
    {
      expect(script, false, "the script ran to its end (give --frames at least 230)");
    }

    return script.failures;
  }
} // namespace

int main(int argc,
         char** argv)
{
  takeSharedFlags(argc, argv);

  Options options;

  if (!parseArguments(argc, argv, options))
  {
    return EXIT_FAILURE;
  }

#ifdef _MSC_VER
  if (options.frames != 0)
  {
    // A failed assertion or an abort must end the run, not wait on a dialog
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
  }
#endif

  try
  {
    return runApp(options) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }
}
