// Headless checks of the texture offset, scale and scroll: the accumulation (utilities/TextureScroll.h), the transform
// the shaders apply (common/TextureTransform.glsl, compiled here as C++), the std430 layouts that carry it and the
// vertices and indices the hit shaders apply it to, and that every shader that samples an object's texture goes through
// it and the renderer fills it in. No engine, no GPU: ctest runs this.
#include "utilities/TextureScroll.h"
#include <glm/geometric.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {

  using glm::vec2;
  using glm::vec4;

#include "TextureTransform.glsl"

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

  bool nearly(const double a,
              const double b,
              const double tolerance = 1e-6)
  {
    return std::fabs(a - b) <= tolerance;
  }

  void checkAccumulation()
  {
    vke::TextureScroll scroll;

    scroll.advance({ 0.5f, -0.25f }, 10.0);
    check(scroll.offset == glm::dvec2(0.0), "the first frame starts where the offset is");

    scroll.advance({ 0.5f, -0.25f }, 11.0);
    check(nearly(scroll.offset.x, 0.5) && nearly(scroll.offset.y, -0.25), "speed times elapsed time");

    scroll.advance({ 0.5f, -0.25f }, 11.0);
    scroll.advance({ 0.5f, -0.25f }, 11.0);
    check(nearly(scroll.offset.x, 0.5), "more submissions in a frame advance nothing");

    scroll.advance({ 0.1f, 0.0f }, 11.0);
    check(nearly(scroll.offset.x, 0.5), "a new speed does not move the texture");

    scroll.advance({ 0.1f, 0.0f }, 12.0);
    check(nearly(scroll.offset.x, 0.6) && nearly(scroll.offset.y, -0.25), "the new speed applies from there on");

    scroll.advance({ 0.0f, 0.0f }, 20.0);
    scroll.advance({ 0.0f, 0.0f }, 30.0);
    check(nearly(scroll.offset.x, 0.6), "a zero speed holds the offset");

    scroll.advance({ 0.1f, 0.0f }, 40.0);
    check(nearly(scroll.offset.x, 0.6), "starting again adds nothing for the time stood still");

    scroll.advance({ 0.1f, 0.0f }, 43.0);
    check(nearly(scroll.offset.x, 0.9), "frames without a submission count in full");
  }

  void checkWrapping()
  {
    vke::TextureScroll scroll;
    const vec2 speed { 0.7f, -1.3f };
    constexpr double frameSeconds = 1.0 / 144.0;
    constexpr int frames = 144 * 3600 * 4; // four hours

    for (int i = 0; i <= frames; ++i)
    {
      scroll.advance(speed, i * frameSeconds);
    }

    const double seconds = frames * frameSeconds;

    check(std::fabs(scroll.offset.x) < 2.0 && std::fabs(scroll.offset.y) < 2.0, "the offset stays within the wrap");

    // What the sampler sees: the distance from the exact answer, in whole repeats taken away
    const auto error = [seconds](const double offset, const float axisSpeed) {
      const double difference = offset - static_cast<double>(axisSpeed) * seconds;

      return std::fabs(difference - 2.0 * std::round(difference / 2.0));
    };

    check(error(scroll.offset.x, speed.x) < 1e-6, "exact after four hours forwards");
    check(error(scroll.offset.y, speed.y) < 1e-6, "exact after four hours backwards");

    vke::TextureScroll leap;
    leap.advance({ 1.0f, 1.0f }, 0.0);
    leap.advance({ 1.0f, 1.0f }, 1e6 + 0.25);
    check(nearly(leap.offset.x, 0.25), "a long gap wraps like the frames it stands for");
  }

  void checkTransform()
  {
    const vec4 identity = vke::packTextureTransform({ 1.0f, 1.0f }, { 0.0f, 0.0f }, glm::dvec2(0.0));
    check(identity == vec4(1.0f, 1.0f, 0.0f, 0.0f), "the defaults are the identity transform");

    for (const float u : { 0.0f, 0.1f, 0.333333f, 0.999f, 1.0f, -3.7f, 250.1f })
    {
      check(transformTextureCoord({ u, u }, identity) == vec2(u, u), "the identity changes no coordinate");
    }

    const vec4 transform = vke::packTextureTransform({ 2.0f, -1.0f }, { 0.25f, 0.5f }, glm::dvec2(0.5, -1.0));
    check(transform == vec4(2.0f, -1.0f, 0.75f, -0.5f), "scale, then offset plus scroll");
    check(transformTextureCoord({ 0.5f, 0.25f }, transform) == vec2(1.75f, -0.75f), "uv * scale + offset + scroll");
  }

  bool refused(const vec2 value)
  {
    try
    {
      vke::requireFiniteTextureValue(value, "test");
    }
    catch (const std::invalid_argument&)
    {
      return true;
    }

    return false;
  }

  void checkValues()
  {
    const float infinity = std::numeric_limits<float>::infinity();
    const float notANumber = std::numeric_limits<float>::quiet_NaN();

    check(refused({ infinity, 0.0f }) && refused({ 0.0f, -infinity }), "infinity is refused");
    check(refused({ notANumber, 0.0f }) && refused({ 0.0f, notANumber }), "NaN is refused");
    check(!refused({ 0.0f, 0.0f }) && !refused({ -5.0f, 1e30f }), "finite values are taken");
  }

  std::string readShader(const std::string& name)
  {
    std::ifstream file(std::string(VKE_SHADERS) + '/' + name);
    std::stringstream contents;
    contents << file.rdbuf();

    check(!contents.str().empty(), name + " can be read");

    return contents.str();
  }

  struct Layout {
    std::map<std::string, size_t> offsets;
    size_t size = 0;
  };

  struct Type {
    size_t size;
    size_t alignment;
  };

  // The std430 size and alignment of each type the checked structs use
  const std::map<std::string, Type> s_types {
    { "mat4", { 64, 16 } }, { "mat3", { 48, 16 } }, { "vec4", { 16, 16 } }, { "vec3", { 12, 16 } }, { "vec2", { 8, 8 } },
    { "uint", { 4, 4 } }, { "float", { 4, 4 } },
    // Buffer references are 64-bit addresses
    { "ModelVertexRef", { 8, 8 } }, { "IndexRef", { 8, 8 } }
  };

  // The std430 offsets of a struct's members. A struct or a member type that is not found fails a check and ends the
  // layout there
  Layout layoutOf(const std::string& shader,
                  const std::string& name)
  {
    const std::string source = readShader(shader);
    const size_t start = source.find("struct " + name + " {");

    if (start == std::string::npos)
    {
      check(false, shader + " has struct " + name);
      return {};
    }

    const std::string body = source.substr(start, source.find("};", start) - start);
    const std::regex member(R"(\n\s*(\w+)\s+(\w+);)");

    Layout layout;
    size_t alignment = 4;

    for (std::sregex_iterator it(body.begin(), body.end(), member), end; it != end; ++it)
    {
      const auto known = s_types.find((*it)[1].str());

      if (known == s_types.end())
      {
        check(false, name + "." + (*it)[2].str() + " has a type with a known layout, not " + (*it)[1].str());
        return layout;
      }

      const Type type = known->second;

      layout.size = (layout.size + type.alignment - 1) / type.alignment * type.alignment;
      layout.offsets[(*it)[2]] = layout.size;
      layout.size += type.size;
      alignment = std::max(alignment, type.alignment);
    }

    layout.size = (layout.size + alignment - 1) / alignment * alignment;

    return layout;
  }

  struct Member {
    const char* name;
    size_t offset;
  };

  void checkOffsets(const Layout& layout,
                    const std::string& name,
                    const std::initializer_list<Member> members)
  {
    for (const auto& [member, offset] : members)
    {
      const auto found = layout.offsets.find(member);

      check(found != layout.offsets.end() && found->second == offset,
            name + " has " + member + " at offset " + std::to_string(offset));
    }
  }

  // The numbers ObjectTable.h, RayTracer.h and Vertex.h assert of their structs
  void checkLayouts()
  {
    const Layout object = layoutOf("common/SceneData.glsl", "ObjectData");
    check(object.size == 144, "ObjectData is 144 bytes");
    checkOffsets(object, "ObjectData", { { "textureTransform", 112 }, { "pickId", 128 } });

    const Layout mesh = layoutOf("rayTracing/HitGeometry.glsl", "MeshInfo");
    check(mesh.size == 64, "MeshInfo is 64 bytes");
    checkOffsets(mesh, "MeshInfo", {
      { "textureTransform", 0 }, { "vertexBuffer", 16 }, { "indexBuffer", 24 }, { "textureIndex", 32 },
      { "specularIndex", 36 }, { "reflectivity", 40 }, { "refractivity", 44 }, { "indexOfRefraction", 48 },
      { "flags", 52 }, { "alphaCutoff", 56 }
    });

    // The hit shaders read the vertex buffers rasterization binds, so the array stride (the size) has to match too
    const Layout vertex = layoutOf("rayTracing/HitGeometry.glsl", "Vertex");
    check(vertex.size == 48, "Vertex is 48 bytes");
    checkOffsets(vertex, "Vertex", { { "pos", 0 }, { "normal", 16 }, { "texCoord", 32 } });
    check(readShader("rayTracing/HitGeometry.glsl").find(
            "layout(buffer_reference, std430) readonly buffer ModelVertexRef {\n  Vertex vertices[];\n};") !=
          std::string::npos, "the vertices are read as std430");
  }

  // A pass that samples an object's texture without the transform would show it somewhere else than the others
  // The text of a source file with every run of white space as one space, so a check does not depend on line breaks
  std::string readStatements(const std::filesystem::path& path)
  {
    std::ifstream file(path);
    std::stringstream text;
    text << file.rdbuf();

    return std::regex_replace(text.str(), std::regex("\\s+"), " ");
  }

  struct Statement {
    const char* file;
    const char* text;
  };

  void checkStatements(const std::filesystem::path& root,
                       const std::initializer_list<Statement> statements)
  {
    for (const auto& [file, text] : statements)
    {
      check(readStatements(root / file).find(text) != std::string::npos, std::string(file) + " has: " + text);
    }
  }

  void checkSamplingShaders()
  {
    constexpr auto vertexTransform =
      "fragTexCoord = transformTextureCoord(inTexCoord, objects[object].textureTransform);";

    checkStatements(VKE_SHADERS, {
      { "renderObject/StandardObject.vert", "layout(location = 4) out vec2 fragTextureCoord;" },
      { "renderObject/StandardObject.vert",
        "fragTextureCoord = transformTextureCoord(inTexCoord, objects[object].textureTransform);" },
      { "renderObject/objects.frag", "layout(location = 4) in vec2 fragTextureCoord;" },
      { "renderObject/objects.frag", "sampleObjectMaterial(fragTextureCoord, texColor, specColor);" },
      { "renderObject/GBufferObjectVertex.glsl", vertexTransform },
      { "renderObject/TexturedPlane.vert", vertexTransform },
      { "renderObject/VelocityObjectVertex.glsl", vertexTransform },
      { "renderObject/ShadowAlphaCutout.vert", vertexTransform },
      { "renderObject/MousePickingAlphaTested.vert", vertexTransform },
      { "rayTracing/HitGeometry.glsl", "texCoord = transformTextureCoord(modelTexCoord, info.textureTransform);" },
      { "rayTracing/HitGeometry.glsl", "vec2 scale = info.textureTransform.xy;" },
      { "rayTracing/HitGeometry.glsl", "gradAcross = scale * footprintGradient(across," },
      { "rayTracing/HitGeometry.glsl", "gradAlong = scale * footprintGradient(along," }
    });

    // It transforms where it samples, so it must sample in one place
    const std::filesystem::path shaders = VKE_SHADERS;
    const std::string magnify = readStatements(shaders / "renderObject/MagnifyWhirlMosaic.frag");
    const std::string sample = "texture(texSampler, ";
    const auto first = magnify.find(sample);

    check(first != std::string::npos && first == magnify.rfind(sample) &&
          magnify.find(sample + "transformTextureCoord(uv, objects[fragObject].textureTransform))") == first,
          "magnifyWhirlMosaic samples once, transformed");
  }

  // A shader that starts to sample an object's texture has to be given transformed coordinates, and is then listed here
  void checkSamplingShadersAreKnown()
  {
    const std::set<std::string> known { "GBufferObjectFragment.glsl", "MagnifyWhirlMosaic.frag",
                                        "MousePickingAlphaTested.frag", "ObjectMaterial.glsl", "objects.frag",
                                        "OutlineMaskAlphaTested.frag", "TexturedPlane.frag",
                                        "ShadowAlphaCutout.frag", "VelocityAlphaCutout.frag" };
    std::set<std::string> found;

    for (const auto& entry : std::filesystem::recursive_directory_iterator(VKE_SHADERS))
    {
      if (!entry.is_regular_file() || entry.path().extension() == ".md")
      {
        continue;
      }

      const std::string text = readStatements(entry.path());

      if (text.find("texSampler") != std::string::npos || text.find("ObjectMaterial.glsl\"") != std::string::npos)
      {
        found.insert(entry.path().filename().string());
      }
    }

    check(found == known, "the shaders that sample an object's texture are the ones checked here");
  }

  // The hit shaders read the index buffers that are bound and built from, so all of those take one index type, as does
  // the buffer of a model's coarser levels, which holds the same indices
  void checkIndexType()
  {
    checkStatements(VKE_SHADERS, { { "rayTracing/IndexRef.glsl", "uint indices[];" } });
    checkStatements(std::filesystem::path(VKE_RENDERER_3D) / "../../assets/objects", {
      { "Model.cpp", "bindIndexBuffer(apart ? *m_buffers.lodIndices : *m_buffers.indices, 0, vk::IndexType::eUint32);" },
      { "ModelBuffers.cpp", ".indexType = vk::IndexType::eUint32," }
    });
  }

  // Both structs default to the identity, so a lost assignment would show nowhere else without a GPU
  void checkRendererFillsTransforms()
  {
    checkStatements(VKE_RENDERER_3D, {
      { "Renderer3D.cpp", "object.advanceTextureScroll(m_frameTime);" },
      { "Renderer3D.cpp", "entry.textureTransform = object.getTextureTransform();" },
      { "RayTracer.cpp", ".textureTransform = renderObject.getTextureTransform()," },
      // Or the ray tracer would keep a scrolling object's mesh info as it first wrote it
      { "RayTracer.cpp", ".scrolls = object.getTextureScroll() != glm::vec2(0.0f)," },
      { "Renderer3D.cpp", "m_tracedInputs.noteScrolled(slot);" }
    });
  }

} // namespace

int main()
{
  try
  {
    checkAccumulation();
    checkWrapping();
    checkTransform();
    checkValues();
    checkLayouts();
    checkIndexType();
    checkSamplingShaders();
    checkSamplingShadersAreKnown();
    checkRendererFillsTransforms();
  }
  catch (const std::exception& e)
  {
    std::cout << "FAIL: " << e.what() << '\n';
    return 1;
  }

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? 0 : 1;
}
