// Headless checks of the foliage geometry layout (Swordfern.h, FoliageLayout.h) and of the shader constants and layouts
// they mirror. No engine, no GPU: ctest runs this.
#include "source/components/renderingManager/renderer3D/foliage/FoliageLayout.h"
#include "source/components/renderingManager/renderer3D/foliage/Swordfern.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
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

  std::string readFile(const char* path)
  {
    std::ifstream file(path);
    std::stringstream buffer;
    buffer << file.rdbuf();

    return buffer.str();
  }

  vke::Swordfern makeFern(const int frondCount,
                          const int frondLength)
  {
    vke::Swordfern fern;
    fern.frondCount = frondCount;
    fern.frondLength = frondLength;

    return fern;
  }

  void testCounts()
  {
    // The raster draw has always been frondLength * 8 + 2 strip vertices per frond
    for (int length = 1; length <= 10; ++length)
    {
      check(vke::swordfern::stripVertexCount(makeFern(21, length)) == static_cast<uint32_t>(length * 8 + 2),
            "a frond's strip has two vertices per row and four rows per unit of length, plus the base row");
    }

    const vke::Swordfern defaults;
    check(vke::swordfern::stripVertexCount(defaults) == 26, "the default fern's strip has 26 vertices");
    check(vke::swordfern::tracedVertexCount(defaults) == 21 * 12 * 6, "the default fern traces 21 fronds of 12 quads");

    // A strip of n vertices has n - 2 triangles; the traced list has three vertices for each, for every frond
    for (const int fronds : { 1, 7, 35 })
    {
      for (const int length : { 1, 3, 10 })
      {
        const vke::Swordfern fern = makeFern(fronds, length);
        const uint32_t stripTriangles = vke::swordfern::stripVertexCount(fern) - 2;

        check(vke::swordfern::tracedVertexCount(fern) == static_cast<uint32_t>(fronds) * stripTriangles * 3,
              "the traced list holds every strip triangle of every frond");
      }
    }

    for (const auto& [fronds, length] : std::array<std::pair<int, int>, 5> {{ { 0, 3 }, { 21, 0 }, { -1, 3 }, { 21, -2 },
                                                                              { 0, 0 } }})
    {
      const vke::Swordfern fern = makeFern(fronds, length);

      check(vke::swordfern::isEmpty(fern), "a fern without fronds or length is empty");
      check(vke::swordfern::stripVertexCount(fern) == 0, "an empty fern draws nothing");
      check(vke::swordfern::tracedVertexCount(fern) == 0, "an empty fern traces nothing");
    }
  }

  // The traced triangles of quad q must be exactly the strip's triangles 2q and 2q + 1, (2q, 2q+1, 2q+2) and
  // (2q+1, 2q+2, 2q+3), whatever their winding (the foliage is double-sided)
  void testQuadCorners()
  {
    const auto& corners = vke::swordfern::quadCorners;

    auto sorted = [](std::array<uint32_t, 3> triangle) {
      std::ranges::sort(triangle);
      return triangle;
    };

    const vke::Swordfern fern = makeFern(1, 3);
    const uint32_t stripVertices = vke::swordfern::stripVertexCount(fern);
    const uint32_t quads = vke::swordfern::tracedVertexCount(fern) / 6;

    check(quads == (stripVertices - 2) / 2, "a frond has one quad per two strip triangles");

    std::vector<int> stripTriangleUses(stripVertices - 2, 0);
    bool inRange = true;

    for (uint32_t quad = 0; quad < quads; ++quad)
    {
      for (uint32_t t = 0; t < 2; ++t)
      {
        const std::array<uint32_t, 3> triangle {
          2 * quad + corners[3 * t],
          2 * quad + corners[3 * t + 1],
          2 * quad + corners[3 * t + 2]
        };

        inRange = inRange && std::ranges::all_of(triangle, [stripVertices](const uint32_t v) { return v < stripVertices; });

        const auto key = sorted(triangle);
        const bool consecutive = key[1] == key[0] + 1 && key[2] == key[0] + 2;

        check(consecutive, "a traced triangle is three consecutive strip vertices, as a strip triangle is");

        if (consecutive && key[0] < stripTriangleUses.size())
        {
          ++stripTriangleUses[key[0]];
        }
      }
    }

    check(inRange, "every corner lies on the frond's strip");
    check(std::ranges::all_of(stripTriangleUses, [](const int uses) { return uses == 1; }),
          "every strip triangle is traced exactly once");
  }

  void testGeometryRanges()
  {
    const std::array<uint32_t, 5> counts { 1512, 0, 2, 600, 3 };
    const std::array<bool, 5> expected { true, false, false, true, true };

    uint32_t total = 0;
    std::vector<vke::FoliageGeometryRange> ranges;

    for (size_t i = 0; i < counts.size(); ++i)
    {
      vke::FoliageGeometryRange range;
      const bool appended = vke::appendFoliageGeometry(range, total, counts[i]);

      check(appended == expected[i], "only a submission with a triangle gets a range");

      if (appended)
      {
        ranges.push_back(range);
      }
    }

    check(ranges.size() == 3, "three ranges laid out");
    check(ranges[0].firstVertex == 0 && ranges[0].vertexCount == 1512, "the first range starts the buffer");
    check(ranges[1].firstVertex == 1512 && ranges[1].vertexCount == 600, "a range follows the previous one, skipping empties");
    check(ranges[2].firstVertex == 2112 && ranges[2].vertexCount == 3, "the last range follows");
    check(total == 2115, "the total is every range's vertices");
  }

  std::string compact(std::string text)
  {
    std::erase_if(text, [](const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; });
    return text;
  }

  void testShaderMirrors()
  {
    const std::string swordfern = readFile(VKE_SWORDFERN_GLSL);
    const std::string generator = readFile(VKE_SWORDFERN_COMP);
    const std::string vertex = readFile(VKE_FOLIAGE_VERTEX_GLSL);

    check(!swordfern.empty() && !generator.empty() && !vertex.empty(), "the shaders were read");

    std::smatch match;
    check(std::regex_search(swordfern, match, std::regex(R"(const\s+int\s+SWORDFERN_ROWS_PER_LENGTH\s*=\s*(\d+)\s*;)")) &&
          std::stoul(match[1]) == vke::swordfern::rowsPerLength,
          "SWORDFERN_ROWS_PER_LENGTH matches swordfern::rowsPerLength");

    std::string corners;
    for (size_t i = 0; i < vke::swordfern::quadCorners.size(); ++i)
    {
      corners += (i ? "," : "") + std::to_string(vke::swordfern::quadCorners[i]);
    }

    const std::string compactGenerator = compact(generator);

    check(compactGenerator.find("constuintSWORDFERN_VERTICES_PER_QUAD=" +
                                std::to_string(vke::swordfern::quadCorners.size()) + "u;") != std::string::npos,
          "SWORDFERN_VERTICES_PER_QUAD is the length of swordfern::quadCorners");
    check(compactGenerator.find("constintSWORDFERN_QUAD_CORNERS[SWORDFERN_VERTICES_PER_QUAD]=int[SWORDFERN_VERTICES_PER_QUAD](" +
                                corners + ");") != std::string::npos,
          "SWORDFERN_QUAD_CORNERS matches swordfern::quadCorners");

    // The generator's index mapping, which tracedVertexCount and testQuadCorners assume: a frond is its quads in order,
    // a quad is SWORDFERN_VERTICES_PER_QUAD vertices, and quad q starts at strip vertex 2q
    check(compactGenerator.find("uint(SWORDFERN_ROWS_PER_LENGTH*fern.frondLength)*SWORDFERN_VERTICES_PER_QUAD;") !=
          std::string::npos, "a frond traces rows-per-length times length quads");
    check(compactGenerator.find("intquad=int(frondVertex/SWORDFERN_VERTICES_PER_QUAD);") != std::string::npos &&
          compactGenerator.find("2*quad+SWORDFERN_QUAD_CORNERS[frondVertex%SWORDFERN_VERTICES_PER_QUAD]") !=
          std::string::npos, "a traced vertex is its quad's corner, quad q starting at strip vertex 2q");

    // The blocks' field order; Swordfern.h static_asserts the C++ structs' offsets (80 bytes of params, at 16 in the
    // generator's block)
    check(compact(swordfern).find("structSwordfernParams{mat4model;intfrondLength;floatpitch;floatbendStrength;floattime;};") !=
          std::string::npos, "SwordfernParams is a mat4 and four scalars, in swordfern::PushConstant's order");
    check(compactGenerator.find("uniformPushConstants{FoliageVertexRefvertices;uintfirstVertex;uintvertexCount;"
                                  "SwordfernParamsfern;};") != std::string::npos,
          "the generator's block is an address, two counts and the params, in swordfern::GeneratorPushConstant's order");

    // FoliageVertex: five tightly packed floats, matching the C++ struct (FoliageLayout.h static_asserts its 20 bytes)
    check(compact(vertex).find("structFoliageVertex{floatpx,py,pz;floatu,v;};") != std::string::npos,
          "FoliageVertex is a position and a texture coordinate in 20 bytes on both sides");
  }

}

int main()
{
  testCounts();
  testQuadCorners();
  testGeometryRanges();
  testShaderMirrors();

  std::cout << g_checks - g_failures << "/" << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
