// Traced glass: black bars behind a thick glass slab that covers their lower half, turned so they are seen through it
// at an angle, and a glass ball in front of a picture. The slab stands on a floor, which shows through its
// bottom. Through the slab the bars are shifted but stay straight and parallel, and the ball shows the picture upside
// down.
//
// --raster           draws without ray tracing
// --main-window      the view fills the window, with no ImGui
// --camera X,Y,Z     the camera's position; it looks along +z
// --frames N         runs N frames, prints the GPU time of the "Trace" span after a warm-up, and exits
#include "../common/testConfig.h"
#include <source/VulkanEngine.h>
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/objects/Model.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/assets/textures/Texture2D.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/lighting/LightingManager.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/pipelines/implementations/vertexInputs/Vertex.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/components/window/PresentMode.h>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

  constexpr uint64_t s_warmupFrames = 60;
  constexpr float s_indexOfRefraction = 1.5f;
  constexpr float s_slabYawDegrees = 40.0f;
  constexpr uint32_t s_sphereRings = 64;
  constexpr uint32_t s_sphereSegments = 128;

  struct Options {
    glm::vec3 camera { 0.0f, 2.2f, -8.0f };
    uint32_t frames = 0;
    bool raster = false;
    bool mainWindow = false;
  };

  struct Scene {
    std::vector<std::shared_ptr<vke::RenderObject>> objects;
    std::shared_ptr<vke::Light> light;
  };

  struct Mesh {
    std::vector<vke::Vertex> vertices;
    std::vector<uint32_t> indices;
  };

  // The "Trace" span's times, one for each frame the profiler has published since the warm-up
  struct TraceTimes {
    uint64_t lastFrame = s_warmupFrames;
    std::vector<double> milliseconds;
  };

  glm::vec3 parsePosition(const std::string& text)
  {
    const size_t first = text.find(',');
    const size_t second = text.find(',', first + 1);

    if (first == std::string::npos || second == std::string::npos)
    {
      throw std::invalid_argument("--camera needs X,Y,Z");
    }

    return { std::stof(text.substr(0, first)),
             std::stof(text.substr(first + 1, second - first - 1)),
             std::stof(text.substr(second + 1)) };
  }

  // The argument after the flag at argv[i], which i is left on
  std::string flagValue(const int argc,
                        char** argv,
                        int& i)
  {
    if (i + 1 >= argc)
    {
      throw std::invalid_argument(std::string(argv[i]) + " needs a value");
    }

    return argv[++i];
  }

  Options parseOptions(const int argc,
                       char** argv)
  {
    Options options;

    for (int i = 1; i < argc; ++i)
    {
      const std::string_view flag = argv[i];

      if (flag == "--raster") options.raster = true;
      else if (flag == "--main-window") options.mainWindow = true;
      else if (flag == "--camera") options.camera = parsePosition(flagValue(argc, argv, i));
      else if (flag == "--frames") options.frames = static_cast<uint32_t>(std::stoul(flagValue(argc, argv, i)));
      else throw std::invalid_argument("usage: glass [--raster] [--main-window] [--camera X,Y,Z] [--frames N]");
    }

    return options;
  }

  vke::EngineConfig createConfig(const Options& options)
  {
    return {
      .window {
        .width = 1280,
        .height = 720,
        .title = "Glass",
        .closeOnEscape = true
      },
      .imGui {
        .useDockspace = !options.mainWindow
      },
      // A GPU held to the display rate may lower its clocks, which would skew the trace time --frames prints
      .rendering {
        .rayTracingEnabled = !options.raster,
        .presentMode = options.frames > 0 ? vke::PresentMode::mailbox : vke::PresentMode::fifo
      }
    };
  }

  // A rectangle from its corners, counter-clockwise seen from the side its normal points to, starting at the texture's
  // bottom left
  void appendQuad(Mesh& mesh,
                  const std::array<glm::vec3, 4>& corners,
                  const glm::vec3 normal)
  {
    constexpr std::array<glm::vec2, 4> texCoords {{ { 0.0f, 1.0f }, { 1.0f, 1.0f }, { 1.0f, 0.0f }, { 0.0f, 0.0f } }};
    const auto first = static_cast<uint32_t>(mesh.vertices.size());

    for (size_t i = 0; i < corners.size(); ++i)
    {
      mesh.vertices.push_back({ .pos = corners[i], .normal = normal, .texCoord = texCoords[i] });
    }

    for (const uint32_t index : { 0u, 1u, 2u, 0u, 2u, 3u })
    {
      mesh.indices.push_back(first + index);
    }
  }

  // A closed box with flat faces, turned about the y axis
  Mesh createBox(const glm::vec3 center,
                 const glm::vec3 halfExtents,
                 const float yawDegrees)
  {
    const glm::mat3 turn { glm::rotate(glm::mat4(1.0f), glm::radians(yawDegrees), { 0.0f, 1.0f, 0.0f }) };
    Mesh mesh;

    for (int axis = 0; axis < 3; ++axis)
    {
      for (const float side : { -1.0f, 1.0f })
      {
        glm::vec3 normal { 0.0f };
        glm::vec3 u { 0.0f };
        glm::vec3 v { 0.0f };
        normal[axis] = side;
        u[(axis + 1) % 3] = 1.0f;
        v[(axis + 2) % 3] = 1.0f;

        // u x v is the positive axis, so the negative face goes round the other way
        const glm::vec3 across = side > 0.0f ? u : v;
        const glm::vec3 up = side > 0.0f ? v : u;
        const auto corner = [&](const glm::vec3 offset) {
          return center + turn * ((normal + offset) * halfExtents);
        };

        appendQuad(mesh, { corner(-across - up), corner(across - up), corner(across + up), corner(up - across) },
                   turn * normal);
      }
    }

    return mesh;
  }

  // A closed sphere with smooth normals
  Mesh createSphere(const glm::vec3 center,
                    const float radius)
  {
    Mesh mesh;

    for (uint32_t ring = 0; ring <= s_sphereRings; ++ring)
    {
      const float polar = glm::pi<float>() * static_cast<float>(ring) / s_sphereRings;

      for (uint32_t segment = 0; segment <= s_sphereSegments; ++segment)
      {
        const float around = glm::two_pi<float>() * static_cast<float>(segment) / s_sphereSegments;
        const glm::vec3 normal { std::sin(polar) * std::cos(around), std::cos(polar),
                                 std::sin(polar) * std::sin(around) };

        mesh.vertices.push_back({ .pos = center + radius * normal, .normal = normal, .texCoord = {} });
      }
    }

    for (uint32_t ring = 0; ring < s_sphereRings; ++ring)
    {
      for (uint32_t segment = 0; segment < s_sphereSegments; ++segment)
      {
        const uint32_t a = ring * (s_sphereSegments + 1) + segment;
        const uint32_t b = a + s_sphereSegments + 1;

        for (const uint32_t index : { a, a + 1, b, a + 1, b + 1, b })
        {
          mesh.indices.push_back(index);
        }
      }
    }

    return mesh;
  }

  std::shared_ptr<vke::RenderObject> createObject(vke::AssetManager& assets,
                                                  const char* texture,
                                                  const Mesh& mesh)
  {
    return assets.loadRenderObject(assets.loadTexture(texture),
                                   assets.loadTexture("assets/textures/blank_specular.png"),
                                   assets.createModel(mesh.vertices, mesh.indices));
  }

  std::shared_ptr<vke::RenderObject> createGlass(vke::AssetManager& assets,
                                                 const Mesh& mesh)
  {
    auto glass = createObject(assets, "assets/textures/white.png", mesh);
    glass->setRefractivity(0.95f);
    glass->setIndexOfRefraction(s_indexOfRefraction);

    return glass;
  }

  // Black bars on the left of the image, behind the slab
  Mesh createBars()
  {
    Mesh mesh;

    for (int i = 0; i < 6; ++i)
    {
      const Mesh bar = createBox({ 0.5f + 0.6f * static_cast<float>(i), 1.8f, 3.0f }, { 0.075f, 1.8f, 0.075f }, 0.0f);
      const auto first = static_cast<uint32_t>(mesh.vertices.size());

      mesh.vertices.insert(mesh.vertices.end(), bar.vertices.begin(), bar.vertices.end());

      for (const uint32_t index : bar.indices)
      {
        mesh.indices.push_back(first + index);
      }
    }

    return mesh;
  }

  // A picture on the right of the image, behind the ball, facing the camera
  Mesh createPicture()
  {
    Mesh mesh;
    appendQuad(mesh, {{ { -0.2f, 0.0f, 3.0f }, { -3.8f, 0.0f, 3.0f }, { -3.8f, 3.6f, 3.0f }, { -0.2f, 3.6f, 3.0f } }},
               { 0.0f, 0.0f, -1.0f });

    return mesh;
  }

  // The slab stands on it, so the bottom of the glass and the floor are in the same plane
  Mesh createFloor()
  {
    Mesh mesh;
    appendQuad(mesh, {{ { 6.0f, 0.0f, -4.0f }, { -6.0f, 0.0f, -4.0f }, { -6.0f, 0.0f, 6.0f }, { 6.0f, 0.0f, 6.0f } }},
               { 0.0f, 1.0f, 0.0f });

    return mesh;
  }

  Scene createScene(const vke::VulkanEngine& renderer)
  {
    const auto assets = renderer.getAssetManager();

    // Ambient only, so colors in the image are the textures'
    return {
      .objects = {
        // The black specular map serves as the bars' color
        createObject(*assets, "assets/textures/blank_specular.png", createBars()),
        createObject(*assets, "assets/textures/texture.jpg", createPicture()),
        createObject(*assets, "assets/textures/white.png", createFloor()),
        createGlass(*assets, createBox({ 1.6f, 1.0f, 0.0f }, { 1.5f, 1.0f, 0.4f }, s_slabYawDegrees)),
        createGlass(*assets, createSphere({ -1.5f, 2.0f, 0.0f }, 0.9f))
      },
      .light = renderer.getLightingManager()->createDirectionalLight({ 0.2f, -1.0f, 0.3f }, { 1.0f, 1.0f, 1.0f },
                                                                     1.0f, 0.0f, 0.0f)
    };
  }

  void placeCamera(vke::View& view,
                   const glm::vec3 position)
  {
    view.setCameraParameters(position,
                             glm::lookAt(position, position + glm::vec3(0.0f, 0.0f, 1.0f), { 0.0f, 1.0f, 0.0f }));
  }

  void submitScene(const vke::VulkanEngine& renderer,
                   const Scene& scene)
  {
    const auto r3d = renderer.getRenderingManager()->getRenderer3D();

    for (const auto& object : scene.objects)
    {
      r3d->renderObject(object, vke::PipelineType::object);
    }

    renderer.getLightingManager()->renderLight(scene.light);
  }

  void recordTraceTime(const vke::VulkanEngine& renderer,
                       TraceTimes& times)
  {
    const auto& statistics = renderer.getRenderingManager()->getProfiler()->getFrameStatistics();

    if (statistics.frameNumber <= times.lastFrame)
    {
      return;
    }

    times.lastFrame = statistics.frameNumber;

    for (const auto& span : statistics.gpu.spans)
    {
      if (span.name == "Trace")
      {
        times.milliseconds.push_back(span.durationMilliseconds);
      }
    }
  }

  void printTraceTimes(std::vector<double>& values)
  {
    if (values.empty())
    {
      std::cout << "no Trace span timed (raster, too few frames, or no GPU timing)\n";
      return;
    }

    std::ranges::sort(values);

    const double mean = std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size());
    const double median = 0.5 * (values[(values.size() - 1) / 2] + values[values.size() / 2]);

    std::cout << "Trace over " << values.size() << " frames: mean " << mean << " ms, median " << median << " ms\n";
  }

  void run(const Options& options)
  {
    vke::VulkanEngine renderer(testConfig(createConfig(options)));

    const auto view = renderer.getRenderingManager()->createView(testView({
      .name = "Scene View",
      .presentation = options.mainWindow ? vke::ViewPresentation::mainWindow : vke::ViewPresentation::imGuiWindow
    }));

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    renderer.getRenderingManager()->getRenderer3D()->disableGrid();

    const Scene scene = createScene(renderer);
    TraceTimes times;

    for (uint32_t frame = 0; renderer.isActive() && (options.frames == 0 || frame < options.frames); ++frame)
    {
      // The dock tree is built by the first frame
      if (frame == 1 && !options.mainWindow)
      {
        renderer.getImGuiInstance()->dockCenter("Scene View");
      }

      placeCamera(*view, options.camera);
      submitScene(renderer, scene);
      renderer.render();
      recordTraceTime(renderer, times);
    }

    if (options.frames > 0)
    {
      printTraceTimes(times.milliseconds);
    }
  }

} // namespace

int main(int argc,
         char** argv)
{
  takeSharedFlags(argc, argv);

  try
  {
    run(parseOptions(argc, argv));
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << std::endl;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}
