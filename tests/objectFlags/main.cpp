// Headless checks of two-sided objects: the per-object bits against the shaders that read them, when an object counts as
// mirrored, and which pipelines get a two-sided variant. No engine, no GPU: ctest runs this.
#include "source/components/pipelines/implementations/common/PipelineTypes.h"
#include "source/components/renderingManager/renderer3D/ObjectFlags.h"
#include <glm/ext/matrix_transform.hpp>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace {

  using vke::PipelineType;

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

  std::string readShader(const std::string& name)
  {
    std::ifstream file(std::string(VKE_SHADER_DIR) + "/" + name);

    return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
  }

  bool declares(const std::string& shader,
                const std::string& constant,
                const uint32_t value)
  {
    return shader.find("const uint " + constant + " = " + std::to_string(value) + "u;") != std::string::npos;
  }

  void checkShaderConstants()
  {
    check(declares(readShader("common/SceneData.glsl"), "objectMirroredFlag", vke::s_objectMirroredFlag),
          "SceneData.glsl has the mirrored bit");
    check(declares(readShader("rayTracing/HitGeometry.glsl"), "meshTwoSidedFlag", vke::s_meshTwoSidedFlag),
          "HitGeometry.glsl has the two-sided bit");
    check(readShader("common/TwoSided.glsl").find("constant_id = 0) const bool isTwoSided = false;") != std::string::npos,
          "TwoSided.glsl takes specialization constant 0, off by default");
    check(declares(readShader("renderObject/CutoutPixel.glsl"), "objectCullBackFlag", vke::s_objectCullBackFlag),
          "CutoutPixel.glsl has the cull back bit");
    check(declares(readShader("skinning/SkinMotion.glsl"), "objectSkinnedFlag", vke::s_objectSkinnedFlag),
          "SkinMotion.glsl has the skinned bit");

    const std::string alphaCutoff = readShader("common/AlphaCutoff.glsl");
    check(alphaCutoff.find("constant_id = 1) const bool isAlphaCutout = false;") != std::string::npos,
          "AlphaCutoff.glsl takes specialization constant 1, off by default");
    check(alphaCutoff.find("const float ALPHA_CUTOFF = 0.5;") != std::string::npos &&
          vke::s_texturedPlaneAlphaCutoff == 0.5f,
          "the textured plane's cutoff is mirrored");
  }

  void checkMirroredFlag()
  {
    const glm::mat4 identity(1.0f);
    const glm::mat4 once = glm::scale(identity, glm::vec3(-1.0f, 2.0f, 3.0f));
    const glm::mat4 twice = glm::scale(identity, glm::vec3(-1.0f, -2.0f, 3.0f));
    const glm::mat4 turned = glm::rotate(once, 2.0f, glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::mat4 moved = glm::translate(identity, glm::vec3(-5.0f, -5.0f, -5.0f));

    check(vke::objectFlags(identity, true) == 0, "an unmirrored object has no bit");
    check(vke::objectFlags(once, true) == vke::s_objectMirroredFlag, "one negative scale mirrors");
    check(vke::objectFlags(twice, true) == 0, "two negative scales only turn");
    check(vke::objectFlags(turned, true) == vke::s_objectMirroredFlag, "a turned mirrored object stays mirrored");
    check(vke::objectFlags(moved, true) == 0, "a translation does not mirror");
    check(vke::objectFlags(once, false) == 0, "a one-sided object has no bit, mirrored or not");
  }

  // Which submissions are cut out, and which passes have a variant to cut them with
  void checkAlphaCutout()
  {
    using vke::appliedAlphaCutoff;

    check(appliedAlphaCutoff(PipelineType::object, 0.25f) == 0.25f, "object follows the object's cutoff");
    check(appliedAlphaCutoff(PipelineType::object, 0.0f) == 0.0f, "object without a cutoff is whole");
    check(appliedAlphaCutoff(PipelineType::texturedPlane, 0.0f) == vke::s_texturedPlaneAlphaCutoff &&
          appliedAlphaCutoff(PipelineType::texturedPlane, 0.9f) == vke::s_texturedPlaneAlphaCutoff,
          "the textured plane keeps its own cutoff");

    check(vke::alphaCutoutOf(PipelineType::object, 0.5f, false).cullsBack, "a one-sided cut-out hides its back");
    check(!vke::alphaCutoutOf(PipelineType::object, 0.5f, true).cullsBack, "a two-sided cut-out shows its back");
    check(!vke::alphaCutoutOf(PipelineType::object, 0.0f, false).cullsBack, "without a cutoff nothing changes");
    check(!vke::alphaCutoutOf(PipelineType::texturedPlane, 0.0f, false).cullsBack, "the plane shows both sides");
    check(vke::alphaCutoutOf(PipelineType::texturedPlane, 0.0f, false) <
          vke::alphaCutoutOf(PipelineType::object, 0.1f, false), "an outline follows the submission with both sides");

    for (const auto type : { PipelineType::ellipticalDots, PipelineType::noisyEllipticalDots, PipelineType::cubeMap,
                             PipelineType::curtain, PipelineType::bumpyCurtain, PipelineType::snake })
    {
      check(appliedAlphaCutoff(type, 0.5f) == 0.0f,
            std::string("draws whole: ") + std::string(vke::pipelineTypeName(type)));
    }

    const auto velocity = vke::velocityPipelineFor(PipelineType::object);
    check(vke::hasAlphaCutoutVariant(PipelineType::object) && velocity &&
          vke::hasAlphaCutoutVariant(velocity->type), "the main and velocity passes cut");
    check(vke::hasAlphaCutoutVariant(PipelineType::gbufferObject) &&
          vke::hasAlphaCutoutVariant(PipelineType::gbufferObjectTraced), "the G-buffer passes cut");
    check(vke::hasAlphaCutoutVariant(PipelineType::shadow) &&
          vke::hasAlphaCutoutVariant(PipelineType::pointLightShadowMap), "the shadow passes cut");
    check(!vke::hasAlphaCutoutVariant(PipelineType::mousePicking), "cut-out picks take the alpha tested pipeline");
  }

  void checkVariants()
  {
    for (const auto type : { PipelineType::object, PipelineType::ellipticalDots, PipelineType::noisyEllipticalDots,
                             PipelineType::cubeMap, PipelineType::curtain, PipelineType::bumpyCurtain,
                             PipelineType::snake })
    {
      check(vke::hasTwoSidedVariant(type), std::string("lit pipeline has a variant: ") + std::string(vke::pipelineTypeName(type)));
    }

    // What the passes besides the main one draw a two-sided object with must show both faces too
    for (const auto type : { PipelineType::object, PipelineType::ellipticalDots, PipelineType::curtain,
                             PipelineType::cubeMap })
    {
      const auto velocity = vke::velocityPipelineFor(type);
      check(velocity && (vke::hasTwoSidedVariant(velocity->type) || velocity->type == PipelineType::velocityCurtain),
            std::string("velocity pass shows both faces: ") + std::string(vke::pipelineTypeName(type)));
    }

    check(vke::hasTwoSidedVariant(PipelineType::gbufferObject), "G-buffer pipeline has a variant");
    check(vke::hasTwoSidedVariant(PipelineType::gbufferObjectTraced), "traced G-buffer pipeline has a variant");
    check(vke::hasTwoSidedVariant(PipelineType::shadow), "spot and directional shadow pipeline has a variant");
    check(vke::hasTwoSidedVariant(PipelineType::pointLightShadowMap), "point shadow pipeline has a variant");
    check(vke::hasTwoSidedVariant(PipelineType::mousePicking), "picking pipeline has a variant");

    check(!vke::hasTwoSidedVariant(PipelineType::texturedPlane), "the textured plane draws both faces already");
    check(!vke::hasTwoSidedVariant(PipelineType::outlineMask), "the outline mask draws both faces already");
    check(!vke::hasTwoSidedVariant(PipelineType::volumeSurface), "volume surfaces are not render objects");
  }

} // namespace

int main()
{
  checkShaderConstants();
  checkMirroredFlag();
  checkVariants();
  checkAlphaCutout();

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? 0 : 1;
}
