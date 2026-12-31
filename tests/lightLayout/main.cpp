// Headless check that the light and shadow structs of Lighting.glsl, laid out by std430, match the C++ ones of
// LightUniforms.h field by field, and that the light set's metadata and camera blocks and light tile binding are
// declared to match in the shaders that read them. No engine, no GPU: ctest runs this.
#include "source/components/lighting/lights/LightUniforms.h"
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

  struct Field {
    std::string type;
    std::string name;
    size_t offset;
    size_t size;

    bool operator==(const Field&) const = default;
  };

  struct Layout {
    std::vector<Field> fields;
    size_t size = 0;
  };

  template <typename T> constexpr std::string_view glslType = "";
  template <> constexpr std::string_view glslType<float> = "float";
  template <> constexpr std::string_view glslType<int32_t> = "int";
  template <> constexpr std::string_view glslType<uint32_t> = "uint";
  template <> constexpr std::string_view glslType<glm::vec2> = "vec2";
  template <> constexpr std::string_view glslType<glm::uvec2> = "uvec2";
  // A buffer device address
  template <> constexpr std::string_view glslType<uint64_t> = "uvec2";
  template <> constexpr std::string_view glslType<glm::vec3> = "vec3";
  template <> constexpr std::string_view glslType<glm::vec4> = "vec4";
  template <> constexpr std::string_view glslType<glm::mat4> = "mat4";
  template <> constexpr std::string_view glslType<std::array<glm::vec4, 4>> = "vec4[4]";
  template <> constexpr std::string_view glslType<std::array<glm::vec4, vke::s_lightCulls>> = "vec4[64]";

#define VKE_FIELD(Struct, member) \
  Field { std::string(glslType<decltype(Struct::member)>), #member, offsetof(Struct, member), sizeof(Struct::member) }

  struct GlslType {
    std::string_view name;
    size_t size;
    size_t alignment;
  };

  // The std430 size and base alignment of the types the structs use
  constexpr std::array glslTypes {
    GlslType{ "float", 4, 4 }, GlslType{ "int", 4, 4 }, GlslType{ "uint", 4, 4 }, GlslType{ "vec2", 8, 8 },
    GlslType{ "uvec2", 8, 8 },
    GlslType{ "vec3", 12, 16 }, GlslType{ "vec4", 16, 16 }, GlslType{ "mat4", 64, 16 }
  };

  size_t roundUp(const size_t value,
                 const size_t alignment)
  {
    return (value + alignment - 1) / alignment * alignment;
  }

  // The declarations between the braces after opening, without comments; empty when there is no such block
  std::string blockBody(const std::string& source,
                        const std::string& opening)
  {
    const size_t start = source.find(opening);
    const size_t end = source.find("\n}", start); // "};", or a block's instance name

    if (start == std::string::npos || end == std::string::npos)
    {
      return "";
    }

    std::istringstream lines(source.substr(start + opening.size(), end - start - opening.size()));
    std::string body;

    for (std::string line; std::getline(lines, line);)
    {
      body += line.substr(0, line.find("//")) + '\n';
    }

    return body;
  }

  // The std430 layout of the block's members, which for members of 4 bytes is also the std140 one; no fields when it is
  // missing or uses a type this check does not know
  Layout parseLayout(const std::string& source,
                     const std::string& opening)
  {
    std::istringstream declarations(blockBody(source, opening));
    Layout layout;
    size_t alignment = 1;

    for (std::string declaration; std::getline(declarations, declaration, ';');)
    {
      std::istringstream words(declaration);
      std::string type;
      std::string member;

      if (!(words >> type >> member))
      {
        continue;
      }

      const auto known = std::ranges::find(glslTypes, std::string_view(type), &GlslType::name);

      if (known == glslTypes.end())
      {
        return {};
      }

      size_t size = known->size;

      if (const size_t bracket = member.find('['); bracket != std::string::npos)
      {
        const std::string count = member.substr(bracket + 1, member.find(']') - bracket - 1);
        size = roundUp(known->size, known->alignment) * std::stoul(count);
        type += '[' + count + ']';
        member.erase(bracket);
      }

      const size_t offset = roundUp(layout.size, known->alignment);
      layout.fields.push_back({ type, member, offset, size });
      layout.size = offset + size;
      alignment = std::max(alignment, known->alignment);
    }

    layout.size = roundUp(layout.size, alignment);

    return layout;
  }

  // Without carriage returns; empty when the file cannot be read
  std::string readFile(const std::string& path)
  {
    std::ifstream file(path);
    std::string text{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
    std::erase(text, '\r');

    return text;
  }

  std::string describe(const Field& field)
  {
    return field.type + ' ' + field.name + " at " + std::to_string(field.offset) + ", " + std::to_string(field.size) +
           " bytes";
  }

  int checkStruct(const std::string& source,
                  const std::string& name,
                  const Layout& expected)
  {
    const Layout actual = parseLayout(source, "\nstruct " + name + " {");

    if (actual.fields == expected.fields && actual.size == expected.size)
    {
      return 0;
    }

    std::cerr << "FAIL: " << name << " is " << actual.size << " bytes in GLSL and " << expected.size << " in C++\n";

    for (size_t i = 0; i < std::max(actual.fields.size(), expected.fields.size()); ++i)
    {
      const std::string glsl = i < actual.fields.size() ? describe(actual.fields[i]) : "nothing";
      const std::string cpp = i < expected.fields.size() ? describe(expected.fields[i]) : "nothing";

      if (glsl != cpp)
      {
        std::cerr << "  GLSL has " << glsl << "; C++ has " << cpp << '\n';
      }
    }

    return 1;
  }

  int checkLightEntries(const std::string& source)
  {
    using P = vke::PointLightUniform;
    using S = vke::SpotLightUniform;
    using D = vke::DirectionalLightUniform;

    return checkStruct(source, "PointLight",
                       { { VKE_FIELD(P, position), VKE_FIELD(P, range), VKE_FIELD(P, color), VKE_FIELD(P, shadowMapIndex),
                           VKE_FIELD(P, ambient), VKE_FIELD(P, diffuse), VKE_FIELD(P, specular), VKE_FIELD(P, viewMask),
                           VKE_FIELD(P, tailPadding) }, sizeof(P) })
         + checkStruct(source, "SpotLight",
                       { { VKE_FIELD(S, position), VKE_FIELD(S, range), VKE_FIELD(S, color), VKE_FIELD(S, shadowMapIndex),
                           VKE_FIELD(S, direction), VKE_FIELD(S, coneAngle), VKE_FIELD(S, ambient),
                           VKE_FIELD(S, diffuse), VKE_FIELD(S, specular), VKE_FIELD(S, viewMask) }, sizeof(S) })
         + checkStruct(source, "DirectionalLight",
                       { { VKE_FIELD(D, direction), VKE_FIELD(D, viewMask), VKE_FIELD(D, color),
                           VKE_FIELD(D, shadowMapIndex), VKE_FIELD(D, ambient), VKE_FIELD(D, diffuse),
                           VKE_FIELD(D, specular), VKE_FIELD(D, padding2), VKE_FIELD(D, tailPadding) }, sizeof(D) });
  }

  // The shaders unpack shadowMapIndex with these two bit ranges (packShadowIndex)
  int checkShadowIndexPacking(const std::string& source)
  {
    int failures = 0;

    failures += source.find("return bitfieldExtract(shadowMapIndex, 0, 16);") == std::string::npos;
    failures += source.find("return bitfieldExtract(uint(shadowMapIndex), 16, 8);") == std::string::npos;

    for (const int32_t map : { 0, 15, -1, -2 })
    {
      const int32_t packed = vke::packShadowIndex(map, 0xA0u);
      failures += static_cast<int16_t>(packed & 0xFFFF) != map;
      failures += ((static_cast<uint32_t>(packed) >> 16u) & 0xFFu) != 0xA0u;
    }

    if (failures != 0)
    {
      std::cout << "FAIL: shadowMapIndex packing\n";
    }

    return failures;
  }

  int checkShadowEntries(const std::string& source)
  {
    using P = vke::PointLightShadowUniform;
    using S = vke::SpotLightShadowUniform;
    using D = vke::DirectionalLightShadowUniform;

    return checkStruct(source, "PointLightShadow",
                       { { VKE_FIELD(P, bias), VKE_FIELD(P, nearPlane), VKE_FIELD(P, range), VKE_FIELD(P, filterRadius),
                           VKE_FIELD(P, strength) }, sizeof(P) })
         + checkStruct(source, "SpotLightShadow",
                       { { VKE_FIELD(S, lightViewProjection), VKE_FIELD(S, bias), VKE_FIELD(S, filterRadius),
                           VKE_FIELD(S, strength), VKE_FIELD(S, padding) }, sizeof(S) })
         + checkStruct(source, "DirectionalLightShadow",
                       { { VKE_FIELD(D, lightView), VKE_FIELD(D, cascadeScales), VKE_FIELD(D, cascadeOffsets),
                           VKE_FIELD(D, bias), VKE_FIELD(D, cascadeCount), VKE_FIELD(D, shadowDistance),
                           VKE_FIELD(D, filterRadius), VKE_FIELD(D, strength) }, sizeof(D) });
  }

  int checkBlock(const std::string& path,
                 const Layout& expected)
  {
    const Layout actual = parseLayout(readFile(path), "uniform PointLightsMetadata {");

    if (actual.fields == expected.fields)
    {
      return 0;
    }

    std::cerr << "FAIL: the metadata block of " << path << " does not match\n";

    return 1;
  }

  // The block recorded for each view, as each of the shaders that declare it has it
  int checkViewDeclarations()
  {
    using C = vke::CameraUniform;

    const Layout camera { { VKE_FIELD(C, position), VKE_FIELD(C, lightTileBase), VKE_FIELD(C, shadowFilterSamples),
                            VKE_FIELD(C, specularHighlights), VKE_FIELD(C, viewMask), VKE_FIELD(C, padding) },
                          sizeof(C) };
    int failures = 0;

    for (const char* path : { VKE_SCENE_LIGHTING_GLSL, VKE_FOLIAGE_SHADING_GLSL, VKE_SMOKE_VERT })
    {
      const Layout actual = parseLayout(readFile(path), "uniform Camera {");

      if (actual.fields != camera.fields || actual.size != camera.size)
      {
        std::cerr << "FAIL: the camera block of " << path << " does not match\n";
        ++failures;
      }
    }

    const Layout hit = parseLayout(readFile(VKE_HIT_LIGHTS_GLSL), "uniform ViewCamera {");

    if (hit.fields != camera.fields || hit.size != camera.size)
    {
      std::cerr << "FAIL: the camera block of the hit shaders does not match\n";
      ++failures;
    }

    // The lighting set's binding of the light tile buffer (LightingManager.cpp)
    if (readFile(VKE_LIGHT_WALK_GLSL).find("#define VKE_LIGHT_TILE_BINDING 11\n") == std::string::npos)
    {
      std::cerr << "FAIL: the light tiles are not read from binding 11\n";
      ++failures;
    }

    return failures;
  }

  // The hit shaders walk the light hierarchy past this many lights, which is when the engine builds it
  int checkCullCount()
  {
    const std::string count = std::to_string(vke::s_lightCulls);

    if (readFile(VKE_HIT_LIGHTS_GLSL).find("const int lightCulls = " + count + ";") != std::string::npos)
    {
      return 0;
    }

    std::cerr << "FAIL: the hit shaders do not take " << count << " cull entries of a type\n";

    return 1;
  }

  // Binding 0, of which the raster and fog shaders declare the counts alone
  int checkMetadataDeclarations()
  {
    using M = vke::LightMetadataUniform;

    const std::vector<Field> counts { VKE_FIELD(M, numPointLights), VKE_FIELD(M, numSpotLights),
                                      VKE_FIELD(M, numDirectionalLights) };
    std::vector<Field> all = counts;
    all.insert(all.end(), { Field { "int", "metadataPadding", offsetof(M, padding), sizeof(M::padding) },
                            VKE_FIELD(M, lightHierarchyAddress), VKE_FIELD(M, pointLightNodes),
                            VKE_FIELD(M, spotLightNodes), VKE_FIELD(M, rangelessPointLights),
                            VKE_FIELD(M, rangelessSpotLights), VKE_FIELD(M, lightHierarchyPadding),
                            VKE_FIELD(M, pointLightCull), VKE_FIELD(M, spotLightCull) });

    return checkBlock(VKE_SCENE_LIGHTING_GLSL, { counts }) + checkBlock(VKE_FOLIAGE_SHADING_GLSL, { counts }) +
           checkBlock(VKE_HIT_LIGHTS_GLSL, { all });
  }

} // namespace

int main()
{
  const std::string source = readFile(VKE_LIGHTING_GLSL);

  if (source.empty())
  {
    std::cerr << "FAIL: cannot read " << VKE_LIGHTING_GLSL << '\n';
    return EXIT_FAILURE;
  }

  const int failures = checkLightEntries(source) + checkShadowIndexPacking(source) + checkShadowEntries(source) +
                       checkMetadataDeclarations() +
                       checkViewDeclarations() + checkCullCount();

  std::cout << 15 - failures << "/15 light layouts match\n";

  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
