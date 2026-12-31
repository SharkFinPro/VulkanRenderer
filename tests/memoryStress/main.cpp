// Loads a configurable amount of high-resolution geometry and textures, to reproduce and measure device memory
// pressure. Flags: --models N, --triangles T (per model), --textures N, --texture-size S, --objects-per-model K,
// --spread F, --frames N (0 = interactive), --warmup N, --raster (ray tracing off), --budget-mib M (0 = automatic),
// --reload (after the frames, releases the scene, loads it again before another frame and runs the frames once more,
// so a scene that fits once but not twice needs its models' memory back at once. Released textures keep theirs until a
// frame is rendered, so the models and two sets of the textures must fit, or the exit code is 3), --lod-pixels P (the
// levels of detail's error in pixels; 0 = off), --finest-lod N, --model PATH (that file, scaled to the spheres' size,
// in place of them), --floor (under the objects, for their shadows), --outline (around every object), --dolly (scripts
// the camera: after the warmup it approaches in steps back and forth, which with hysteresis switch few levels), --fly
// (instead, it flies low over all rows and back once in the measured frames), --turn (it turns around once, over the
// middle of the rows), --mirror (it looks away from all objects, into a mirror), --no-residency (textures keep every
// level, whatever the budget), --max-texture N (no texture holds a mip level with a larger side), --fps N (caps the
// frame rate, so that the camera moves as in play), --texture-floor (loads only the coarsest mip levels), --refine-at
// N (the frame that asks for all of them, while frames go on), --cycle-levels N (asks for other levels of every
// texture each N frames, and for all of them for the last third of the measured frames), --texture PATH (that file in
// place of the generated one), --distinct (another file for each texture and another sphere for each model, as in a
// real scene; without it the first one that the derived data cache stores serves all others of the run), --model-files
// (the spheres come from files, which only then let go of their geometry on the CPU once the cache has it),
// --finest-model-lod N (the GPU holds no finer level of detail of any model), --cycle-models N (each N frames another
// finest level, and the model itself for the last third of the measured frames), --cache-dir PATH (the cache's
// directory, as in every test app; off without it. It is kept, so the second of two runs finds what the first one
// stored: delete it, or name another one, to measure a run that stores), --no-cache (off all the same),
// --compression fast (as in every test app: the textures are compressed), --texture-alpha (the generated ones have
// alpha, which takes other blocks). Textures
// beyond the number of objects are loaded but never drawn. Exit codes: 0 success, 1 other error (a texture without the
// levels it was asked for is one), 2 bad arguments, 3 out of memory.
#include "../common/ModelFile.h"
#include "../common/testConfig.h"
#include "CompressionReport.h"
#include "GeometryReport.h"
#include "LodReport.h"
#include "ResidencyReport.h"
#include "TextureLevels.h"
#include <source/components/assets/AssetManager.h>
#include <source/components/assets/cache/DerivedDataCache.h>
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/imGui/ImGuiInstance.h>
#include <source/components/lighting/LightingManager.h>
#include <source/components/pipelines/implementations/common/PipelineTypes.h>
#include <source/components/pipelines/implementations/vertexInputs/Vertex.h>
#include <source/components/profiler/Profiler.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/components/window/PresentMode.h>
#include <source/VulkanEngine.h>
#include <vulkan/vulkan_raii.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <new>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>
#ifdef _MSC_VER
#include <crtdbg.h>
#endif
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#endif

namespace {

  constexpr int EXIT_USAGE = 2;
  constexpr int EXIT_OUT_OF_MEMORY = 3;
  constexpr uint32_t MAX_TRIANGLES = 20'000'000;
  constexpr uint32_t MAX_TEXTURE_SIZE = 8192;
  constexpr uint64_t MAX_OBJECTS = 100'000;
  // Frames past the last measured one to wait for its statistics
  constexpr uint64_t MAX_DRAIN_FRAMES = 16;
  // Changes with what the texture writer produces, so that an older file is not reused
  constexpr int TEXTURE_FILE_VERSION = 1;
  constexpr size_t TGA_HEADER_BYTES = 18;
  constexpr double MEBIBYTE = 1024.0 * 1024.0;

  struct Options {
    uint32_t models = 64;
    uint32_t triangles = 200'000;
    uint32_t textures = 16;
    uint32_t textureSize = 2048;
    uint32_t objectsPerModel = 1;
    uint32_t frames = 0;
    uint32_t warmup = 60;
    uint32_t budgetMebibytes = 0;
    float spread = 2.5f;
    uint32_t finestLod = 0;
    uint32_t refineAt = 0;
    uint32_t cycleLevels = 0;
    uint32_t maxTexture = 0;
    uint32_t finestModelLod = 0;
    uint32_t cycleModels = 0;
    uint32_t fps = 0;
    float lodPixels = 1.0f;
    std::string model;
    std::string texture;
    bool raster = false;
    bool reload = false;
    bool floor = false;
    bool outline = false;
    bool dolly = false;
    bool fly = false;
    bool mirror = false;
    bool turn = false;
    bool noResidency = false;
    bool textureFloor = false;
    bool textureAlpha = false;
    bool distinct = false;
    bool modelFiles = false;
    bool noCache = false;
  };

  struct Geometry {
    std::vector<vke::Vertex> vertices;
    std::vector<uint32_t> indices;
  };

  struct Scene {
    std::vector<std::shared_ptr<vke::Texture2D>> textures;
    std::vector<std::shared_ptr<vke::Model>> models;
    std::vector<std::shared_ptr<vke::RenderObject>> objects;
    std::shared_ptr<vke::Model> floorModel;
    std::shared_ptr<vke::RenderObject> floor;
    std::shared_ptr<vke::Light> light;
  };

  struct Samples {
    std::vector<double> frame;
    std::vector<double> gpu;
    // Counted from the start of this run, as lastProfiledFrame is; FrameStatistics::frameNumber also counts the frames
    // of the run before a reload
    uint64_t framesBefore = 0;
    uint64_t framesRendered = 0;
    uint64_t lastProfiledFrame = 0;
    LodReport lods;
    ResidencyReport residency;
    GeometryReport geometry;
    CompressionReport compression;
  };

  using Clock = std::chrono::steady_clock;

  template <typename T>
  bool parseValue(const std::string_view text,
                  T& value)
  {
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    return result.ec == std::errc() && result.ptr == text.data() + text.size();
  }

  // Not from_chars, which Apple's libc++ lacks for floating point
  bool parseFloat(const std::string_view text,
                  float& value)
  {
    const std::string terminated(text);
    char* end = nullptr;
    value = std::strtof(terminated.c_str(), &end);

    return !terminated.empty() && end == terminated.c_str() + terminated.size();
  }

  bool parsePath(const std::string_view flag,
                 const std::string_view text,
                 Options& options)
  {
    std::string* const path = flag == "--model" ? &options.model
                              : flag == "--texture" ? &options.texture : nullptr;

    if (path != nullptr)
    {
      *path = text;
    }

    return path != nullptr && !text.empty();
  }

  bool parseFlag(const std::string_view flag,
                 const std::string_view text,
                 Options& options)
  {
    struct Target {
      std::string_view name;
      uint32_t* value;
    };

    const std::array<Target, 15> targets {{
      { "--models", &options.models },
      { "--triangles", &options.triangles },
      { "--textures", &options.textures },
      { "--texture-size", &options.textureSize },
      { "--objects-per-model", &options.objectsPerModel },
      { "--frames", &options.frames },
      { "--warmup", &options.warmup },
      { "--budget-mib", &options.budgetMebibytes },
      { "--finest-lod", &options.finestLod },
      { "--refine-at", &options.refineAt },
      { "--cycle-levels", &options.cycleLevels },
      { "--max-texture", &options.maxTexture },
      { "--finest-model-lod", &options.finestModelLod },
      { "--cycle-models", &options.cycleModels },
      { "--fps", &options.fps }
    }};

    for (const Target& target : targets)
    {
      if (flag == target.name)
      {
        return parseValue(text, *target.value);
      }
    }

    return parsePath(flag, text, options) ||
           (flag == "--spread" && parseFloat(text, options.spread)) ||
           (flag == "--lod-pixels" && parseFloat(text, options.lodPixels));
  }

  bool parseSwitch(const std::string_view flag,
                   Options& options)
  {
    struct Target {
      std::string_view name;
      bool* value;
    };

    const std::array<Target, 14> targets {{
      { "--raster", &options.raster },
      { "--reload", &options.reload },
      { "--floor", &options.floor },
      { "--outline", &options.outline },
      { "--dolly", &options.dolly },
      { "--fly", &options.fly },
      { "--turn", &options.turn },
      { "--mirror", &options.mirror },
      { "--no-residency", &options.noResidency },
      { "--texture-floor", &options.textureFloor },
      { "--texture-alpha", &options.textureAlpha },
      { "--distinct", &options.distinct },
      { "--model-files", &options.modelFiles },
      { "--no-cache", &options.noCache }
    }};

    for (const Target& target : targets)
    {
      if (flag == target.name)
      {
        *target.value = true;
        return true;
      }
    }

    return false;
  }

  bool validOptions(const Options& options)
  {
    const uint64_t objects = static_cast<uint64_t>(options.models) * options.objectsPerModel;
    const bool counts = options.textures >= 1 && objects >= 1 && objects <= MAX_OBJECTS;
    const bool triangles = options.triangles >= 8 && options.triangles <= MAX_TRIANGLES;
    const bool size = std::has_single_bit(options.textureSize) && options.textureSize >= 4 &&
                      options.textureSize <= MAX_TEXTURE_SIZE;

    return counts && triangles && size && std::isfinite(options.spread) && options.spread > 0.0f;
  }

  bool parseOptions(const int argc,
                    char** argv,
                    Options& options)
  {
    for (int i = 1; i < argc; ++i)
    {
      const std::string_view flag = argv[i];

      if (!parseSwitch(flag, options) && (i + 1 >= argc || !parseFlag(flag, argv[++i], options)))
      {
        return false;
      }
    }

    return validOptions(options);
  }

  void suppressCrashDialogs()
  {
#ifdef _MSC_VER
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    for (const int type : { _CRT_WARN, _CRT_ERROR, _CRT_ASSERT })
    {
      _CrtSetReportMode(type, _CRTDBG_MODE_FILE);
      _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
    }
#endif

#ifdef _WIN32
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
  }

  // A checker over a two-axis gradient, so that every mip level differs, opaque or with another gradient of alpha
  void writeTgaPixels(std::ofstream& file,
                      const uint32_t size,
                      const bool alpha)
  {
    const uint32_t cell = std::max(size / 16, 1u);
    std::vector<unsigned char> row(static_cast<size_t>(size) * 4);

    for (uint32_t y = 0; y < size; ++y)
    {
      for (uint32_t x = 0; x < size; ++x)
      {
        const bool dark = ((x / cell) + (y / cell)) % 2 == 0;
        unsigned char* pixel = &row[static_cast<size_t>(x) * 4];
        pixel[0] = dark ? 40 : 220;
        pixel[1] = static_cast<unsigned char>(y * 255 / size);
        pixel[2] = static_cast<unsigned char>(x * 255 / size);
        pixel[3] = alpha ? static_cast<unsigned char>(255 - (x + y) * 64 / size) : 255;
      }

      file.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
    }
  }

  void writeTgaFile(const std::filesystem::path& path,
                    const uint32_t size,
                    const bool alpha)
  {
    std::array<unsigned char, TGA_HEADER_BYTES> header {};
    header[2] = 2; // Uncompressed true color
    header[12] = static_cast<unsigned char>(size & 0xff);
    header[13] = static_cast<unsigned char>(size >> 8);
    header[14] = header[12];
    header[15] = header[13];
    header[16] = 32;
    header[17] = 8; // Eight alpha bits

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
    writeTgaPixels(file, size, alpha);
    file.close();

    if (file.fail())
    {
      throw std::runtime_error("Failed to write " + path.string());
    }
  }

  std::filesystem::path generatedDirectory()
  {
    return std::filesystem::temp_directory_path() / "vke-memoryStress";
  }

  // An uncompressed 32-bit TGA in the temp directory, reused by later runs
  std::string createTextureFile(const uint32_t size,
                                const bool alpha)
  {
    const auto directory = generatedDirectory();
    std::filesystem::create_directories(directory);
    const auto path = directory / ("texture_v" + std::to_string(TEXTURE_FILE_VERSION) + "_" +
                                   std::to_string(size) + (alpha ? "_alpha" : "") + ".tga");
    const uint64_t expected = TGA_HEADER_BYTES + static_cast<uint64_t>(size) * size * 4;

    std::error_code error;
    if (std::filesystem::file_size(path, error) == expected && !error)
    {
      return path.string();
    }

    // Renamed into place when complete, so that no run reads a partly written file
    auto temporary = path;
    temporary += "." + std::to_string(Clock::now().time_since_epoch().count()) + ".tmp";
    writeTgaFile(temporary, size, alpha);
    std::filesystem::rename(temporary, path);

    return path.string();
  }

  // A copy of the file for this texture, reused by later runs. The same texels, but another file to the engine.
  std::string createTextureCopy(const std::string& path,
                                const uint32_t index)
  {
    const std::filesystem::path source(path);
    const auto directory = generatedDirectory() / "copies";
    std::filesystem::create_directories(directory);
    const auto copy = directory / (source.stem().string() + "_" + std::to_string(index) + source.extension().string());

    std::error_code error;
    if (std::filesystem::file_size(copy, error) != std::filesystem::file_size(source) || error)
    {
      std::filesystem::copy_file(source, copy, std::filesystem::copy_options::overwrite_existing);
    }

    return copy.string();
  }

  // Segments are twice the rings, and the pole rows have one triangle per segment
  uint32_t sphereRings(const uint32_t triangles)
  {
    const double rings = (1.0 + std::sqrt(1.0 + static_cast<double>(triangles))) * 0.5;
    return std::max(static_cast<uint32_t>(std::lround(rings)), 2u);
  }

  std::vector<vke::Vertex> sphereVertices(const uint32_t rings,
                                          const uint32_t segments)
  {
    std::vector<vke::Vertex> vertices;
    vertices.reserve(static_cast<size_t>(rings + 1) * (segments + 1));

    for (uint32_t ring = 0; ring <= rings; ++ring)
    {
      const float v = static_cast<float>(ring) / static_cast<float>(rings);
      const float polar = v * std::numbers::pi_v<float>;

      for (uint32_t segment = 0; segment <= segments; ++segment)
      {
        const float u = static_cast<float>(segment) / static_cast<float>(segments);
        const float azimuth = u * 2.0f * std::numbers::pi_v<float>;
        const glm::vec3 point { std::sin(polar) * std::cos(azimuth), std::cos(polar),
                                std::sin(polar) * std::sin(azimuth) };

        vertices.push_back({ .pos = point, .normal = point, .texCoord = { u, v } });
      }
    }

    return vertices;
  }

  // Counter-clockwise seen from outside
  std::vector<uint32_t> sphereIndices(const uint32_t rings,
                                      const uint32_t segments)
  {
    std::vector<uint32_t> indices;
    indices.reserve(static_cast<size_t>(6) * segments * (rings - 1));

    for (uint32_t ring = 0; ring < rings; ++ring)
    {
      for (uint32_t segment = 0; segment < segments; ++segment)
      {
        const uint32_t top = ring * (segments + 1) + segment;
        const uint32_t bottom = top + segments + 1;

        if (ring > 0)
        {
          indices.insert(indices.end(), { top, top + 1, bottom });
        }

        if (ring + 1 < rings)
        {
          indices.insert(indices.end(), { top + 1, bottom + 1, bottom });
        }
      }
    }

    return indices;
  }

  Geometry createSphere(const uint32_t triangles)
  {
    const uint32_t rings = sphereRings(triangles);

    return {
      .vertices = sphereVertices(rings, rings * 2),
      .indices = sphereIndices(rings, rings * 2)
    };
  }

  // A little larger with each index, so that no two are the same model
  Geometry createDistinctSphere(const Geometry& sphere,
                                const uint32_t index)
  {
    Geometry distinct = sphere;

    for (vke::Vertex& vertex : distinct.vertices)
    {
      vertex.pos *= 1.0f + static_cast<float>(index) * 1.0e-4f;
    }

    return distinct;
  }

  // The sphere as a file, reused by later runs
  std::string createSphereFile(const Geometry& sphere,
                               const uint32_t index)
  {
    const auto directory = generatedDirectory() / "models";
    std::filesystem::create_directories(directory);
    const auto path = directory / ("sphere_" + std::to_string(sphere.indices.size() / 3) + "_" +
                                   std::to_string(index) + ".glb");

    if (!std::filesystem::exists(path))
    {
      // Renamed into place when complete, so that no run reads a partly written file
      auto temporary = path;
      temporary += ".tmp";
      ModelFile::write(temporary, sphere.vertices, sphere.indices);
      std::filesystem::rename(temporary, path);
    }

    return path.string();
  }

  std::shared_ptr<vke::Model> loadSphere(vke::AssetManager& assets,
                                         const Options& options,
                                         const Geometry& sphere,
                                         const uint32_t index)
  {
    const Geometry distinct = options.distinct ? createDistinctSphere(sphere, index) : Geometry {};
    const Geometry& used = options.distinct ? distinct : sphere;

    if (options.modelFiles)
    {
      return assets.loadModel(createSphereFile(used, options.distinct ? index : 0).c_str());
    }

    return assets.createModel(used.vertices, used.indices);
  }

  uint32_t objectCount(const Options& options)
  {
    return options.models * options.objectsPerModel;
  }

  uint32_t gridColumns(const Options& options)
  {
    return std::max(static_cast<uint32_t>(std::ceil(std::sqrt(objectCount(options) * 0.5))), 1u);
  }

  // Rows move apart with distance, so that most objects are small on screen
  float rowDepth(const Options& options,
                 const uint32_t row)
  {
    const auto r = static_cast<float>(row);
    return options.spread * (r + 0.25f * r * r);
  }

  // A model file's objects are as large as the spheres, and stand where they would
  float objectScale(const Options& options,
                    const vke::Model& model)
  {
    const glm::vec3 size = model.getBounds().max - model.getBounds().min;

    return options.model.empty() ? 1.0f : 2.0f / std::max({ size.x, size.y, size.z });
  }

  glm::vec3 objectCenter(const Options& options,
                         const vke::Model& model)
  {
    return options.model.empty() ? glm::vec3(0.0f) : (model.getBounds().min + model.getBounds().max) * 0.5f;
  }

  // One for each texture with --distinct, or one for all
  std::vector<std::string> texturePaths(const Options& options)
  {
    std::vector<std::string> paths { options.texture.empty()
                                       ? createTextureFile(options.textureSize, options.textureAlpha)
                                       : options.texture };

    for (uint32_t i = 1; options.distinct && i < options.textures; ++i)
    {
      paths.push_back(createTextureCopy(paths.front(), i));
    }

    return paths;
  }

  void loadTextures(vke::AssetManager& assets,
                    const Options& options,
                    const std::vector<std::string>& paths,
                    Scene& scene)
  {
    if (options.textures > objectCount(options))
    {
      std::cerr << "warning: " << options.textures - objectCount(options)
                << " textures are loaded but never drawn, as there are fewer objects than textures" << std::endl;
    }

    std::cout << "loading " << options.textures << " textures from " << paths.front()
              << (options.distinct ? " and copies of it" : "") << std::endl;

    const auto start = Clock::now();

    const auto residency = options.textureFloor ? vke::TextureResidency::floor : vke::TextureResidency::full;

    for (uint32_t i = 0; i < options.textures; ++i)
    {
      scene.textures.push_back(assets.loadTexture(paths[i % paths.size()].c_str(), true, residency));
    }

    std::cout << "textures loaded in " << std::chrono::duration<double>(Clock::now() - start).count() << " s"
              << std::endl;
  }

  void loadModels(vke::AssetManager& assets,
                  const Options& options,
                  const Geometry& sphere,
                  Scene& scene)
  {
    std::cout << "loading " << options.models << " models of " << sphere.indices.size() / 3 << " triangles"
              << std::endl;

    for (uint32_t i = 0; i < options.models; ++i)
    {
      scene.models.push_back(options.model.empty() ? loadSphere(assets, options, sphere, i)
                                                   : assets.loadModel(options.model.c_str()));
    }
  }

  void loadObjects(vke::AssetManager& assets,
                   const Options& options,
                   Scene& scene)
  {
    const uint32_t count = objectCount(options);
    const uint32_t columns = gridColumns(options);
    const auto specularMap = assets.loadTexture("assets/textures/blank_specular.png");
    std::cout << "creating " << count << " render objects" << std::endl;

    for (uint32_t i = 0; i < count; ++i)
    {
      const auto object = assets.loadRenderObject(scene.textures[i % scene.textures.size()], specularMap,
                                                  scene.models[i % scene.models.size()]);
      const float x = (static_cast<float>(i % columns) - static_cast<float>(columns - 1) * 0.5f) * options.spread;
      const float scale = objectScale(options, *object->getModel());
      object->setScale(scale);
      object->setPosition(glm::vec3(x, 0.0f, rowDepth(options, i / columns)) -
                          objectCenter(options, *object->getModel()) * scale);
      scene.objects.push_back(object);
    }
  }

  void loadFloor(vke::AssetManager& assets,
                 const Options& options,
                 Scene& scene)
  {
    const float width = static_cast<float>(gridColumns(options)) * options.spread;
    const float depth = rowDepth(options, (objectCount(options) - 1) / gridColumns(options)) + options.spread * 2.0f;
    constexpr glm::vec3 up { 0.0f, 1.0f, 0.0f };

    const std::array<vke::Vertex, 4> vertices {{
      { .pos = { -width, -1.0f, -options.spread }, .normal = up, .texCoord = { 0.0f, 0.0f } },
      { .pos = { width, -1.0f, -options.spread }, .normal = up, .texCoord = { 1.0f, 0.0f } },
      { .pos = { -width, -1.0f, depth }, .normal = up, .texCoord = { 0.0f, 1.0f } },
      { .pos = { width, -1.0f, depth }, .normal = up, .texCoord = { 1.0f, 1.0f } }
    }};
    constexpr std::array<uint32_t, 6> indices { 0, 2, 1, 1, 2, 3 };

    scene.floorModel = assets.createModel(vertices, indices);
    scene.floor = assets.loadRenderObject(assets.loadTexture("assets/textures/white.png"),
                                          assets.loadTexture("assets/textures/blank_specular.png"), scene.floorModel);
  }

  // Before the first row, as wide as all of them. In place of the floor.
  void loadMirror(vke::AssetManager& assets,
                  const Options& options,
                  Scene& scene)
  {
    const float width = static_cast<float>(gridColumns(options)) * options.spread;
    const float z = -options.spread * 3.0f;
    constexpr glm::vec3 normal { 0.0f, 0.0f, 1.0f };

    const std::array<vke::Vertex, 4> vertices {{
      { .pos = { -width, -width, z }, .normal = normal, .texCoord = { 0.0f, 0.0f } },
      { .pos = { width, -width, z }, .normal = normal, .texCoord = { 1.0f, 0.0f } },
      { .pos = { -width, width, z }, .normal = normal, .texCoord = { 0.0f, 1.0f } },
      { .pos = { width, width, z }, .normal = normal, .texCoord = { 1.0f, 1.0f } }
    }};
    constexpr std::array<uint32_t, 6> indices { 0, 1, 2, 1, 3, 2 };

    scene.floorModel = assets.createModel(vertices, indices);
    scene.floor = assets.loadRenderObject(assets.loadTexture("assets/textures/white.png"),
                                          assets.loadTexture("assets/textures/blank_specular.png"), scene.floorModel);
    scene.floor->setReflectivity(1.0f);
  }

  // By type: the error category behind code() differs between the engine's DLL and this executable
  bool isOutOfMemory(const std::exception& error)
  {
    return dynamic_cast<const std::bad_alloc*>(&error) != nullptr ||
           dynamic_cast<const vk::OutOfDeviceMemoryError*>(&error) != nullptr ||
           dynamic_cast<const vk::OutOfHostMemoryError*>(&error) != nullptr ||
           dynamic_cast<const vk::TooManyObjectsError*>(&error) != nullptr;
  }

  int reportFailure(const std::exception& error,
                    const std::string& progress)
  {
    const bool outOfMemory = isOutOfMemory(error);
    std::cerr << (outOfMemory ? "out of memory " : "failed ") << progress << ": " << error.what() << std::endl;

    return outOfMemory ? EXIT_OUT_OF_MEMORY : EXIT_FAILURE;
  }

  // Returns EXIT_SUCCESS, or the exit code after reporting how far loading got
  int loadScene(const vke::VulkanEngine& renderer,
                const Options& options,
                const Geometry& sphere,
                Scene& scene)
  {
    try
    {
      const auto assets = renderer.getAssetManager();
      const std::vector<std::string> paths = texturePaths(options);
      const auto start = Clock::now();

      loadTextures(*assets, options, paths, scene);
      loadModels(*assets, options, sphere, scene);
      loadObjects(*assets, options, scene);

      if (options.floor)
      {
        loadFloor(*assets, options, scene);
      }
      else if (options.mirror)
      {
        loadMirror(*assets, options, scene);
      }

      scene.light = renderer.getLightingManager()->createPointLight({ 0.0f, 12.0f, 0.0f }, { 1.0f, 1.0f, 1.0f },
                                                                    0.033f, 0.75f, 1.0f);

      std::cout << "loaded in " << std::chrono::duration<double>(Clock::now() - start).count() << " s" << std::endl;
    }
    catch (const std::exception& e)
    {
      return reportFailure(e, "after " + std::to_string(scene.models.size()) + " models and " +
                              std::to_string(scene.textures.size()) + " textures");
    }

    return EXIT_SUCCESS;
  }

  double toMebibytes(const uint64_t bytes)
  {
    return static_cast<double>(bytes) / MEBIBYTE;
  }

  void displayMemory(const vke::FrameStatistics& statistics)
  {
    const auto& memory = statistics.memory;

    ImGui::Begin("Memory");
    ImGui::Text("Budget available: %s", memory.budgetAvailable ? "yes" : "no");
    ImGui::Text("Device local usage: %.1f MiB", toMebibytes(memory.deviceLocalUsageBytes));
    ImGui::Text("Device local budget: %.1f MiB", toMebibytes(memory.deviceLocalBudgetBytes));
    ImGui::Text("Effective budget: %.1f MiB (%s)", toMebibytes(memory.effectiveBudgetBytes),
                vke::memoryPressureName(memory.pressure));
    ImGui::Text("Engine used: %.1f MiB", toMebibytes(memory.engineUsedBytes));
    ImGui::Text("Engine reserved: %.1f MiB", toMebibytes(memory.engineReservedBytes));
    ImGui::Text("Texture levels: %.1f of %.1f MiB", toMebibytes(memory.textureResidentBytes),
                toMebibytes(memory.textureFullBytes));
    ImGui::Text("Frame: %.3f ms", statistics.cpu.frameMilliseconds);
    ImGui::End();
  }

  void runFrame(vke::VulkanEngine& renderer,
                const Scene& scene,
                const Options& options,
                const uint64_t frameIndex)
  {
    // The first frame has built the dock tree
    if (frameIndex == 1)
    {
      renderer.getImGuiInstance()->dockCenter("Scene View");
      renderer.getImGuiInstance()->dockBottom("Memory");
    }

    displayMemory(renderer.getRenderingManager()->getProfiler()->getFrameStatistics());

    const auto r3d = renderer.getRenderingManager()->getRenderer3D();
    for (const auto& object : scene.objects)
    {
      r3d->renderObject(object, vke::PipelineType::object);

      if (options.outline)
      {
        r3d->renderOutline(object, { 1.0f, 0.5f, 0.0f, 1.0f });
      }
    }

    if (scene.floor)
    {
      r3d->renderObject(scene.floor, vke::PipelineType::object);
    }

    renderer.getLightingManager()->renderLight(scene.light);
    renderer.render();
  }

  // Approaches the objects after the warmup, stepping back and forth on the way
  void moveCamera(vke::View& view,
                  const Options& options,
                  const uint64_t frameIndex)
  {
    const uint64_t moved = frameIndex > options.warmup ? frameIndex - options.warmup : 0;
    const float progress = static_cast<float>(moved) / static_cast<float>(std::max(options.frames, 1u));
    const float approach = std::min(progress, 1.0f) * options.spread * 2.0f;
    // Far more than a frame's approach, so an object crosses each level's distance many times
    const float step = frameIndex % 2 == 0 ? options.spread * 0.03f : 0.0f;
    const glm::vec3 position { 0.0f, options.spread * 1.5f, -options.spread * 3.0f + approach + step };

    view.setCameraParameters(position, glm::lookAt(position, position + glm::vec3(0.0f, 0.0f, 1.0f),
                                                   glm::vec3(0.0f, 1.0f, 0.0f)));
  }

  float sceneDepth(const Options& options)
  {
    return rowDepth(options, (objectCount(options) - 1) / gridColumns(options));
  }

  // Over the rows and back, looking ahead, or all around from above their middle
  void moveCameraFar(vke::View& view,
                     const Options& options,
                     const uint64_t frameIndex)
  {
    const uint64_t moved = frameIndex > options.warmup ? frameIndex - options.warmup : 0;
    const float progress = std::min(static_cast<float>(moved) / static_cast<float>(std::max(options.frames, 1u)), 1.0f);

    if (options.mirror)
    {
      const glm::vec3 position { 0.0f, options.spread * 0.25f, -options.spread * 1.5f };
      view.setCameraParameters(position, glm::lookAt(position, position - glm::vec3(0.0f, 0.0f, 1.0f),
                                                     glm::vec3(0.0f, 1.0f, 0.0f)));
      return;
    }

    const float start = -options.spread * 3.0f;
    const float way = options.fly ? 1.0f - std::abs(1.0f - 2.0f * progress) : 0.5f;
    const float angle = options.turn ? progress * 2.0f * std::numbers::pi_v<float> : 0.0f;

    const glm::vec3 position { 0.0f, options.spread * 0.75f, start + way * (sceneDepth(options) - start) };
    const glm::vec3 direction { std::sin(angle), 0.0f, std::cos(angle) };

    view.setCameraParameters(position, glm::lookAt(position, position + direction, glm::vec3(0.0f, 1.0f, 0.0f)));
  }

  vke::LodCamera lodCamera(const vke::View& view,
                           const Options& options)
  {
    const auto extent = view.getExtent();
    // Its aspect ratio and planes don't matter to the levels
    const glm::mat4 projection = glm::perspective(glm::radians(view.getFieldOfView()), 1.0f, 0.1f, 1000.0f);

    return vke::makeLodCamera(view.getCameraPosition(), projection, static_cast<float>(extent.height),
                              options.lodPixels);
  }

  // The number of frames of a run up to its last measured one
  uint64_t measuredEnd(const Options& options)
  {
    return static_cast<uint64_t>(options.warmup) + options.frames;
  }

  // Statistics arrive some frames late, so a GPU time is kept by the frame it belongs to
  void recordFrame(const vke::VulkanEngine& renderer,
                   const Options& options,
                   const uint64_t frameIndex,
                   const double frameMilliseconds,
                   Samples& samples)
  {
    if (frameIndex >= options.warmup && frameIndex < measuredEnd(options))
    {
      samples.frame.push_back(frameMilliseconds);
    }

    const auto& statistics = renderer.getRenderingManager()->getProfiler()->getFrameStatistics();
    if (statistics.frameNumber <= samples.framesBefore + samples.lastProfiledFrame)
    {
      return;
    }

    samples.lastProfiledFrame = statistics.frameNumber - samples.framesBefore;

    const bool measured = samples.lastProfiledFrame > options.warmup &&
                          samples.lastProfiledFrame <= measuredEnd(options);
    if (measured && statistics.gpu.available)
    {
      samples.gpu.push_back(statistics.gpu.frameMilliseconds);
    }
  }

  bool isComplete(const Options& options,
                  const Samples& samples,
                  const uint64_t frameIndex)
  {
    const uint64_t end = measuredEnd(options);

    return options.frames > 0 && frameIndex >= end &&
           (samples.lastProfiledFrame >= end || frameIndex >= end + MAX_DRAIN_FRAMES);
  }

  // The last run of a cycle ends with every level
  TextureLevels textureLevels(const Options& options,
                              const bool last)
  {
    TextureLevels::Script script {
      .warmup = options.warmup,
      .refineAt = options.refineAt,
      .cycle = options.cycleLevels
    };

    if (last && options.frames > 0)
    {
      script.settleAt = measuredEnd(options) - options.frames / 3;
    }

    return TextureLevels(script);
  }

  // Whether the frame index decides where the camera is
  bool isScripted(const Options& options)
  {
    return options.dolly || options.fly || options.turn || options.mirror;
  }

  void scriptCamera(vke::View& view,
                    const Options& options,
                    const uint64_t frameIndex)
  {
    if (options.dolly)
    {
      moveCamera(view, options, frameIndex);
    }
    else if (isScripted(options))
    {
      moveCameraFar(view, options, frameIndex);
    }
  }

  void cycleModels(vke::AssetManager& assets,
                   const Options& options,
                   const uint64_t frameIndex)
  {
    if (options.cycleModels > 0 && frameIndex % options.cycleModels == 0)
    {
      const bool settles = options.frames > 0 && frameIndex + options.frames / 3 >= measuredEnd(options);

      assets.setFinestModelLod(settles ? 0 : static_cast<uint32_t>(frameIndex / options.cycleModels * 3 % 4));
    }
  }

  void addReports(const vke::VulkanEngine& renderer,
                  const vke::View& view,
                  const Scene& scene,
                  const Options& options,
                  const uint64_t frameIndex,
                  Samples& samples)
  {
    const auto& statistics = renderer.getRenderingManager()->getProfiler()->getFrameStatistics();
    const bool measured = frameIndex >= options.warmup;

    samples.lods.addFrame(scene.objects, scene.models, lodCamera(view, options), frameIndex);
    samples.residency.addFrame(*renderer.getAssetManager(), scene.textures, statistics, frameIndex, measured);
    samples.geometry.addFrame(scene.models, statistics, frameIndex, measured);
  }

  // Returns EXIT_SUCCESS, or the exit code after reporting the frame that failed
  int runLoop(vke::VulkanEngine& renderer,
              vke::View& view,
              const Scene& scene,
              const Options& options,
              TextureLevels& levels,
              Samples& samples)
  {
    uint64_t frameIndex = 0;
    samples.lods = {};
    samples.residency = {};
    samples.geometry = {};
    try
    {
      while (renderer.isActive() && !isComplete(options, samples, frameIndex))
      {
        const auto start = Clock::now();

        scriptCamera(view, options, frameIndex);
        cycleModels(*renderer.getAssetManager(), options, frameIndex);
        levels.update(*renderer.getAssetManager(), scene.textures, frameIndex);
        runFrame(renderer, scene, options, frameIndex);

        if (options.frames > 0)
        {
          const double milliseconds = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
          recordFrame(renderer, options, frameIndex, milliseconds, samples);
          levels.addFrame(milliseconds, frameIndex);
          samples.compression.addFrame(renderer.getRenderingManager()->getProfiler()->getFrameStatistics(),
                                       milliseconds, frameIndex, frameIndex >= options.warmup);
          addReports(renderer, view, scene, options, frameIndex, samples);
        }

        ++frameIndex;
      }
    }
    catch (const std::exception& e)
    {
      return reportFailure(e, "in frame " + std::to_string(frameIndex));
    }

    samples.framesRendered = frameIndex;

    if (samples.frame.size() < options.frames)
    {
      std::cerr << "window closed after " << samples.frame.size() << " of " << options.frames << " measured frames"
                << std::endl;
      return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
  }

  void printTimes(const std::string_view name,
                  std::vector<double>& values)
  {
    if (values.empty())
    {
      return;
    }

    std::ranges::sort(values);

    double sum = 0.0;
    for (const double value : values)
    {
      sum += value;
    }

    const auto p95 = static_cast<size_t>(std::ceil(0.95 * static_cast<double>(values.size()))) - 1;

    std::cout << name << " mean ms: " << sum / static_cast<double>(values.size()) << '\n'
              << name << " p95 ms: " << values[p95] << '\n'
              << name << " max ms: " << values.back() << '\n';
  }

  void printScene(const Options& options,
                  const Geometry& sphere)
  {
    const uint64_t textureBytes = static_cast<uint64_t>(options.textureSize) * options.textureSize * 4 * 4 / 3 *
                                  options.textures;
    const uint64_t geometryBytes = (sphere.vertices.size() * sizeof(vke::Vertex) +
                                    sphere.indices.size() * sizeof(uint32_t)) * options.models;

    std::cout << "ray tracing requested: " << (options.raster ? "no" : "yes") << '\n'
              << "models: " << options.models << '\n'
              << "triangles per model: " << sphere.indices.size() / 3 << '\n'
              << "objects: " << objectCount(options) << '\n'
              << "level of detail error in pixels: " << options.lodPixels << '\n'
              << "finest level of detail: " << options.finestLod << '\n'
              << "textures: " << options.textures << '\n'
              << "texture size: " << options.textureSize << '\n'
              << "estimated texture bytes: " << textureBytes << '\n'
              << "estimated geometry bytes: " << geometryBytes << '\n';
  }

  void printStatistics(const vke::FrameStatistics& statistics)
  {
    if (statistics.frameNumber == 0)
    {
      std::cout << "frame statistics: not available" << std::endl;
      return;
    }

    const auto& memory = statistics.memory;

    std::cout << "budgetAvailable: " << (memory.budgetAvailable ? "true" : "false") << '\n'
              << "deviceLocalUsage MiB: " << toMebibytes(memory.deviceLocalUsageBytes) << '\n'
              << "deviceLocalBudget MiB: " << toMebibytes(memory.deviceLocalBudgetBytes) << '\n'
              << "effectiveBudget MiB: " << toMebibytes(memory.effectiveBudgetBytes) << '\n'
              << "memory pressure: " << vke::memoryPressureName(memory.pressure) << '\n'
              << "engineUsed MiB: " << toMebibytes(memory.engineUsedBytes) << '\n'
              << "engineReserved MiB: " << toMebibytes(memory.engineReservedBytes) << '\n'
              << "texture levels resident MiB: " << toMebibytes(memory.textureResidentBytes) << '\n'
              << "texture levels in all MiB: " << toMebibytes(memory.textureFullBytes) << '\n'
              << "texture memory spare MiB: " << toMebibytes(memory.textureSpareBytes) << '\n'
              << "draw calls: " << statistics.commands.drawCalls << '\n'
              << "drawn triangles: " << statistics.commands.triangles << std::endl;
  }

  void printCache(const vke::CacheStatistics& cache)
  {
    std::cout << "cache hits: " << cache.hits << '\n'
              << "cache misses: " << cache.misses << '\n'
              << "cache read MiB: " << toMebibytes(cache.bytesRead) << '\n'
              << "cache written MiB: " << toMebibytes(cache.bytesWritten) << " in " << cache.entriesWritten
              << " entries, " << cache.entriesDropped << " dropped" << (cache.busy ? " (not done)" : "") << '\n'
              << "cache entries evicted: " << cache.entriesEvicted << '\n';
  }

  void printPresentation(const vke::VulkanEngine& renderer,
                         const vke::View& view)
  {
    const auto renderingManager = renderer.getRenderingManager();
    const auto extent = view.getExtent();

    std::cout << "present mode: " << vke::toString(renderingManager->getActivePresentMode()) << " (requested "
              << vke::toString(renderingManager->getPresentMode()) << ")\n"
              << "view size: " << extent.width << 'x' << extent.height << '\n';
  }

  // What the process holds, where the system says it
  void printProcess()
  {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX counters {};

    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                sizeof(counters)))
    {
      constexpr size_t mebibyte = 1024 * 1024;

      std::cout << "process MiB: " << counters.PrivateUsage / mebibyte << " private, "
                << counters.WorkingSetSize / mebibyte << " working set\n";
    }
#endif
  }

  void printReport(const vke::VulkanEngine& renderer,
                   const vke::View& view,
                   const Options& options,
                   const Geometry& sphere,
                   const Scene& scene,
                   Samples& samples)
  {
    std::cout << std::fixed << std::setprecision(1);
    printScene(options, sphere);
    printPresentation(renderer, view);
    std::cout << "measured frames: " << samples.frame.size() << '\n'
              << "gpu samples: " << samples.gpu.size() << '\n'
              << std::setprecision(3);
    printTimes("frame", samples.frame);
    printTimes("gpu", samples.gpu);
    samples.lods.print(scene.objects);
    std::cout << std::setprecision(1);
    samples.residency.print();
    samples.compression.print(renderer.getRenderingManager()->getProfiler()->getFrameStatistics());
    printProcess();
    samples.geometry.print(scene.models, renderer.getRenderingManager()->getProfiler()->getFrameStatistics());
    printStatistics(renderer.getRenderingManager()->getProfiler()->getFrameStatistics());
    printCache(renderer.getAssetManager()->getCacheStatistics());
  }

  vke::EngineConfig createConfig(const Options& options)
  {
    return {
      .window {
        .width = 1280,
        .height = 720,
        .title = "Memory Stress",
        .closeOnEscape = true
      },
      .camera {
        .position = { 0.0f, options.spread * 1.5f, -options.spread * 3.0f }
      },
      // A detached window would change what is rendered and presented between runs
      .imGui {
        .detachableWindows = false
      },
      // Vsync would hold the timings to the display rate
      .rendering {
        .rayTracingEnabled = !options.raster,
        .presentMode = vke::PresentMode::mailbox,
        .frameRateLimit = static_cast<float>(options.fps),
        .levelOfDetail {
          .pixelError = options.lodPixels,
          .finestLevel = options.finestLod
        }
      },
      .memory {
        .deviceBudgetBytes = static_cast<uint64_t>(options.budgetMebibytes) * 1024 * 1024
      }
    };
  }

  // Hands everything to the engine; no frame is rendered before the reload
  void releaseScene(vke::AssetManager& assets,
                    Scene& scene)
  {
    std::cout << "releasing the scene" << std::endl;

    for (auto& object : scene.objects)
    {
      assets.release(std::move(object));
    }

    for (auto& model : scene.models)
    {
      assets.release(std::move(model));
    }

    for (auto& texture : scene.textures)
    {
      assets.release(std::move(texture));
    }

    assets.release(std::move(scene.floor));
    assets.release(std::move(scene.floorModel));

    scene = {};
  }

  // Returns EXIT_SUCCESS, or the exit code of the part that failed
  int runLevels(vke::VulkanEngine& renderer,
                vke::View& view,
                const Scene& scene,
                const Options& options,
                const bool last,
                Samples& samples)
  {
    TextureLevels levels = textureLevels(options, last);
    const int result = runLoop(renderer, view, scene, options, levels, samples);

    if (result != EXIT_SUCCESS)
    {
      return result;
    }

    if (options.frames > 0 && (options.refineAt > 0 || options.cycleLevels > 0))
    {
      levels.print();
      printTimes("changing frame", levels.getFrames());
    }

    return levels.check(scene.textures) ? EXIT_SUCCESS : EXIT_FAILURE;
  }

  int loadAndRun(vke::VulkanEngine& renderer,
                 vke::View& view,
                 const Options& options,
                 const Geometry& sphere,
                 Scene& scene,
                 Samples& samples)
  {
    int result = loadScene(renderer, options, sphere, scene);

    if (result == EXIT_SUCCESS)
    {
      result = runLevels(renderer, view, scene, options, !options.reload, samples);
    }

    if (result == EXIT_SUCCESS && options.reload)
    {
      releaseScene(*renderer.getAssetManager(), scene);
      samples = { .framesBefore = samples.framesRendered };
      result = loadScene(renderer, options, sphere, scene);

      if (result == EXIT_SUCCESS)
      {
        result = runLevels(renderer, view, scene, options, true, samples);
      }
    }

    return result;
  }

  int run(const Options& options)
  {
    const Geometry sphere = createSphere(options.triangles);
    vke::EngineConfig config = testConfig(createConfig(options));
    config.assets.cache.enabled = config.assets.cache.enabled && !options.noCache;
    config.assets.residency.enabled = !options.noResidency;
    config.assets.residency.maxTextureDimension = options.maxTexture;
    config.assets.residency.finestModelLod = options.finestModelLod;
    vke::VulkanEngine renderer(config);

    const auto view = renderer.getRenderingManager()->createView(testView(
      { .name = "Scene View", .camera = isScripted(options) ? nullptr : renderer.getCamera(),
        .farPlane = std::max(1000.0f, sceneDepth(options) * 1.5f) }));

    ImGui::SetCurrentContext(vke::ImGuiInstance::getImGuiContext());

    Scene scene;
    Samples samples;
    const int result = loadAndRun(renderer, *view, options, sphere, scene, samples);

    // The engine goes on without a view it has no memory for, whose frames measure nothing
    if (result == EXIT_SUCCESS && options.frames > 0 && view->getExtent() == vk::Extent2D {})
    {
      std::cerr << "out of memory: the view is not rendered" << std::endl;
      return EXIT_OUT_OF_MEMORY;
    }

    if (result == EXIT_SUCCESS && options.frames > 0)
    {
      printReport(renderer, *view, options, sphere, scene, samples);
    }

    return result;
  }

} // namespace

int main(int argc, char** argv)
{
  takeSharedFlags(argc, argv);

  suppressCrashDialogs();

  try
  {
    Options options;
    if (!parseOptions(argc, argv, options))
    {
      std::cerr << "Usage: memoryStress [--models N (>= 1)] [--triangles T (8 to " << MAX_TRIANGLES << ")]"
                << " [--textures N (>= 1)] [--texture-size S (power of two, 4 to " << MAX_TEXTURE_SIZE << ")]"
                << " [--objects-per-model K (>= 1)] [--spread F (> 0)] [--frames N] [--warmup N] [--raster]"
                << " [--budget-mib M] [--reload] [--lod-pixels P] [--finest-lod N] [--model PATH] [--floor] [--outline]"
                << " [--dolly] [--fly] [--turn] [--mirror]"
                << " [--no-residency] [--max-texture N] [--fps N] [--texture-floor] [--refine-at N] [--cycle-levels N]"
                << " [--texture PATH] [--distinct] [--model-files] [--finest-model-lod N] [--cycle-models N] [--no-cache] [--cache-dir PATH]"
                << " [--compression none|fast] [--texture-alpha]"
                << " (models times objects per model at most " << MAX_OBJECTS << ")"
                << std::endl;
      return EXIT_USAGE;
    }

    return run(options);
  }
  catch (const std::exception& e)
  {
    return reportFailure(e, "during startup or shutdown");
  }
}
