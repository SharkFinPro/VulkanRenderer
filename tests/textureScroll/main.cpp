// Headless checks of the texture offset, scale and scroll: the accumulation (utilities/TextureScroll.h), the transform
// the shaders apply (common/TextureTransform.glsl, compiled here as C++), the std430 layouts that carry it, and that
// every shader that samples an object's texture goes through it. No engine, no GPU: ctest runs this.
#include "utilities/TextureScroll.h"
#include <glm/geometric.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <regex>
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

  // The std430 offsets of a struct's members
  Layout layoutOf(const std::string& shader,
                  const std::string& name)
  {
    struct Type {
      size_t size;
      size_t alignment;
    };

    const std::map<std::string, Type> types {
      { "mat4", { 64, 16 } }, { "mat3", { 48, 16 } }, { "vec4", { 16, 16 } }, { "vec2", { 8, 8 } }, { "uint", { 4, 4 } }, { "float", { 4, 4 } }
    };

    const std::string source = readShader(shader);
    const size_t start = source.find("struct " + name + " {");
    const std::string body = source.substr(start, source.find("};", start) - start);
    const std::regex member(R"(\n\s*(\w+)\s+(\w+);)");

    Layout layout;
    size_t alignment = 4;

    for (std::sregex_iterator it(body.begin(), body.end(), member), end; it != end; ++it)
    {
      const Type type = types.at((*it)[1]);

      layout.size = (layout.size + type.alignment - 1) / type.alignment * type.alignment;
      layout.offsets[(*it)[2]] = layout.size;
      layout.size += type.size;
      alignment = std::max(alignment, type.alignment);
    }

    layout.size = (layout.size + alignment - 1) / alignment * alignment;

    return layout;
  }

  // The numbers ObjectTable.h and RayTracer.h assert of their structs
  void checkLayouts()
  {
    const Layout object = layoutOf("common/SceneData.glsl", "ObjectData");
    check(object.size == 144, "ObjectData is 144 bytes");
    check(object.offsets.at("textureTransform") == 112 && object.offsets.at("pickId") == 128,
          "ObjectData's offsets");

    const Layout mesh = layoutOf("rayTracing/HitGeometry.glsl", "MeshInfo");
    check(mesh.size == 48, "MeshInfo is 48 bytes");
    check(mesh.offsets.at("textureTransform") == 0 && mesh.offsets.at("vertexOffset") == 16, "MeshInfo's offsets");
  }

  // A pass that samples an object's texture without the transform would show it somewhere else than the others
  void checkSamplingShaders()
  {
    for (const char* shader : { "renderObject/StandardObject.vert", "renderObject/GBufferObjectVertex.glsl",
                                "renderObject/TexturedPlane.vert", "renderObject/VelocityObject.vert",
                                "renderObject/MousePickingAlphaTested.vert", "renderObject/MagnifyWhirlMosaic.frag",
                                "rayTracing/HitGeometry.glsl" })
    {
      check(readShader(shader).find("transformTextureCoord(") != std::string::npos,
            std::string(shader) + " transforms its texture coordinates");
    }
  }

} // namespace

int main()
{
  checkAccumulation();
  checkWrapping();
  checkTransform();
  checkValues();
  checkLayouts();
  checkSamplingShaders();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? 0 : 1;
}
