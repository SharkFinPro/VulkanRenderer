// Headless checks of the light shading in shaders/common/LightShading.glsl, compiled as C++. No engine, no GPU: ctest
// runs this.
#include <glm/glm.hpp>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>

namespace shader {

  using namespace glm;

#include "shaders/common/LightShading.glsl"

} // namespace shader

namespace {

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

  bool nearlyEqual(const glm::vec3& a,
                   const glm::vec3& b)
  {
    return glm::all(glm::lessThanEqual(glm::abs(a - b), glm::vec3(1e-6f)));
  }

  // The three terms of a light seen at an angle where each is above 0 and different per channel
  struct Terms {
    glm::vec3 ambient;
    glm::vec3 diffuse;
    glm::vec3 specular;
  };

  Terms terms()
  {
    const glm::vec3 surface(0.8f, 0.6f, 0.4f);
    const glm::vec3 normal(0.0f, 1.0f, 0.0f);
    const glm::vec3 lightDir = glm::normalize(glm::vec3(0.5f, 1.0f, 0.0f));

    return {
      shader::getStandardAmbient(0.2f, surface),
      shader::getDiffuseFromDirection(lightDir, 0.5f, normal, surface),
      shader::getSpecularFromDirection(lightDir, 0.7f, { -0.4f, 1.0f, 0.1f }, glm::vec3(0.0f), normal, 8.0f)
    };
  }

  glm::vec3 combine(const Terms& t,
                    const float litFraction,
                    const glm::vec3& lightColor,
                    const float attenuation)
  {
    return shader::combineLight(t.ambient, t.diffuse, t.specular, litFraction, lightColor, attenuation);
  }

  void testTerms()
  {
    const Terms t = terms();

    check(t.ambient.r > 0.0f && t.diffuse.r > 0.0f && t.specular.r > 0.0f, "every term is above 0");
    check(t.specular.r == t.specular.g && t.specular.g == t.specular.b, "the specular term has no color of its own");

    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    const glm::vec3 below = shader::getSpecularFromDirection(-up, 0.7f, up, glm::vec3(0.0f), up, 8.0f);
    check(below == glm::vec3(0.0f), "a light behind the surface has no highlight");
  }

  // The highlight follows the viewer it is given: at the mirror direction it is at full strength, elsewhere weaker
  void testViewer()
  {
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    const glm::vec3 lightDir = glm::normalize(glm::vec3(1.0f, 1.0f, 0.0f));
    const auto highlight = [&](const glm::vec3& viewer) {
      return shader::getSpecularFromDirection(lightDir, 0.7f, viewer, glm::vec3(0.0f), up, 32.0f).r;
    };

    check(std::abs(highlight({ -3.0f, 3.0f, 0.0f }) - 0.7f) < 1e-5f, "full highlight seen along the reflection");
    check(highlight({ 3.0f, 3.0f, 0.0f }) < 1e-5f, "no highlight seen from the light's side");
  }

  void testColors()
  {
    const Terms t = terms();
    const float attenuation = 0.75f;

    for (const float lit : { 0.0f, 0.5f, 1.0f })
    {
      check(combine(t, lit, glm::vec3(0.0f), attenuation) == glm::vec3(0.0f), "a black light adds nothing");

      const glm::vec3 red = combine(t, lit, { 1.0f, 0.0f, 0.0f }, attenuation);
      check(red.r > 0.0f && red.g == 0.0f && red.b == 0.0f, "a red light adds only red");
    }

    check(shader::ambientLight(0.2f, glm::vec3(1.0f), glm::vec3(0.0f), 1.0f) == glm::vec3(0.0f),
          "a black light's ambient adds nothing");

    const glm::vec3 color(1.0f, 0.5f, 0.25f);
    const glm::vec3 none(0.0f);

    // Shadow takes the diffuse and specular and leaves the ambient, still in the light's color
    check(nearlyEqual(combine(t, 0.0f, color, 1.0f), t.ambient * color), "shadowed ambient is in the light's color");
    check(nearlyEqual(shader::ambientLight(0.2f, glm::vec3(0.8f, 0.6f, 0.4f), color, 1.0f), t.ambient * color),
          "ambientLight is in the light's color");
    check(nearlyEqual(shader::combineLight(none, t.diffuse, none, 1.0f, color, 1.0f), t.diffuse * color),
          "diffuse is scaled by the color once");
    check(nearlyEqual(shader::combineLight(none, none, t.specular, 1.0f, color, 1.0f), t.specular * color),
          "specular is scaled by the color once");
  }

  void testLitFraction()
  {
    const Terms t = terms();
    const glm::vec3 white(1.0f);
    const glm::vec3 lit = combine(t, 1.0f, white, 1.0f);
    const glm::vec3 shadowed = combine(t, 0.0f, white, 1.0f);

    check(nearlyEqual(lit, t.ambient + t.diffuse + t.specular), "a white light adds ambient, diffuse and specular");
    check(nearlyEqual(shadowed, t.ambient), "a shadowed light adds only ambient");
    check(nearlyEqual(combine(t, 0.5f, white, 1.0f), (lit + shadowed) * 0.5f), "half lit is the midpoint");
    check(nearlyEqual(combine(t, 1.0f, white, 0.5f), lit * 0.5f), "attenuation scales the whole result");
    check(nearlyEqual(shader::ambientLight(0.2f, glm::vec3(0.8f, 0.6f, 0.4f), white, 1.0f), t.ambient),
          "ambientLight is the shadowed result");
  }

  std::string readShader(const std::string& name)
  {
    std::ifstream file(std::string(VKE_SHADER_DIR) + "/" + name);
    check(file.good(), name + " opens");

    return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
  }

  size_t count(const std::string_view text,
               const std::string_view word)
  {
    size_t found = 0;

    for (size_t at = text.find(word); at != std::string_view::npos; at = text.find(word, at + word.size()))
    {
      ++found;
    }

    return found;
  }

  // A shader adds a light's ambient only through ambientLight or combineLight, which apply the color
  void testAmbientIsShared()
  {
    for (const char* name : { "common/SurfaceLighting.glsl", "rayTracing/HitShading.glsl", "rayTracing/volume.rchit" })
    {
      const std::string source = readShader(name);

      check(count(source, "getStandardAmbient") == count(source, "vec3 a = getStandardAmbient")
              && count(source, "mbient *") == 0,
            std::string(name) + " adds no ambient of its own");
      check(count(source, "ambientLight(") > 0, std::string(name) + " uses the shared ambient result");
    }
  }

  // Only smoke and foliage, which have no highlight, apply a light's color outside LightShading.glsl
  void testColorIsShared()
  {
    const std::string lighting = readShader("common/Lighting.glsl");

    check(count(lighting, "return combineLight(") == 6, "the six Phong functions return what combineLight gives");
    check(count(lighting, "* light.color") == count(lighting, "* color * light.color"),
          "no Phong term is multiplied by the light's color");
    check(count(readShader("rayTracing/HitShading.glsl"), "return combineLight(a, d, s,") == 1,
          "HitShading.glsl combines its terms in combineLight");
  }

  // A traced hit's viewer is its ray's origin, not the camera
  void testHitViewer()
  {
    const std::string object = readShader("rayTracing/object.rchit");
    const std::string volume = readShader("rayTracing/volume.rchit");

    const std::string shading = readShader("rayTracing/HitShading.glsl");
    const std::string compute = readShader("rayTracing/RayQueryShading.glsl");

    check(count(object, "amera.position") == 0 && count(shading, "amera.position") == 0 &&
            count(volume, "amera.position") == 0,
          "no hit is viewed from the camera");
    check(count(shading, "getSpecularFromDirection(L, specular, viewer,") == 1 &&
            count(object, "hit.specular, gl_WorldRayOriginEXT, fragPos);") == 1,
          "object.rchit views a hit from the ray's origin");
    check(count(compute, "surface.viewer = eye;") == 1 && count(compute, "surface.viewer = rayOrigin;") == 1,
          "the ray query shading views a hit from its ray's origin");
    check(count(volume, "gl_WorldRayOriginEXT, 32, lit)") == 3,
          "volume.rchit views a hit from the ray's origin for every kind of light");
  }

  // Soft shadow edges need the shadow itself as the lit fraction, for every kind of light
  void testShadowIsTheLitFraction()
  {
    check(count(readShader("common/SurfaceLighting.glsl"), "camera.position, 32, shadow)") == 3,
          "SurfaceLighting.glsl passes the shadow as the lit fraction");
  }

  // Forward and deferred views light surfaces with the one loop, and none of the shaders keeps a loop of its own
  void testSurfaceLightingIsShared()
  {
    for (const char* name : { "renderObject/objects.frag", "volumeSurface/VolumeSurface.frag",
                              "lighting/DeferredLighting.frag" })
    {
      const std::string source = readShader(name);

      check(count(source, "surfaceLighting(") == 1 && count(source, "nextLight(") == 0
              && count(source, "numDirectionalLights") == 0 && count(source, "mbientLight(") == 0,
            std::string(name) + " lights through SurfaceLighting.glsl alone");
    }
  }

} // namespace

int main()
{
  testTerms();
  testViewer();
  testColors();
  testLitFraction();
  testAmbientIsShared();
  testColorIsShared();
  testHitViewer();
  testShadowIsTheLitFraction();
  testSurfaceLightingIsShared();

  std::cout << g_checks - g_failures << '/' << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
