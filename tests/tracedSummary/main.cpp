// Headless checks of what the ray traced path asks of the traced objects. TraceFeatures (utilities/TraceFeatures.h)
// counts exactly the changes of an object's bits, and RenderObject tells it every new value. TracedSummary answers every
// question, and gives RayViewClasses masks, as asking every traced object would, without reading the batches' objects in
// a still frame. No engine, no GPU: ctest runs this.
#include "../objectSubmission/Allocations.h"
#include "components/renderingManager/renderer3D/ObjectBatch.h"
#include "components/renderingManager/renderer3D/RayViewClasses.h"
#include "components/renderingManager/renderer3D/SubmittedObjects.h"
#include "components/renderingManager/renderer3D/TracedSummary.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <random>
#include <string>
#include <vector>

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

  constexpr float s_nan = std::numeric_limits<float>::quiet_NaN();

  // What of a render object decides its features, set as RenderObject's setters set it
  struct Object {
    float reflectivity = 0.0f;
    float refractivity = 0.0f;
    float alphaCutoff = 0.0f;
    bool twoSided = false;
    glm::mat4 model { 1.0f };
    vke::Revision revision;
    vke::TraceFeatures features;

    void setReflectivity(const float value)
    {
      if (revision.assign(reflectivity, value))
      {
        features.setReflectivity(value);
      }
    }

    void setRefractivity(const float value)
    {
      if (revision.assign(refractivity, value))
      {
        features.setRefractivity(value);
      }
    }

    void setAlphaCutoff(const float value)
    {
      if (revision.assign(alphaCutoff, value))
      {
        features.setAlphaCutoff(value);
      }
    }

    void setTwoSided(const bool value)
    {
      if (revision.assign(twoSided, value))
      {
        features.setTwoSided(value);
      }
    }

    void place(const glm::vec3 position,
               const glm::vec3 scale,
               const float angle)
    {
      const glm::quat orientation = glm::angleAxis(angle, glm::normalize(glm::vec3(1.0f, 2.0f, 3.0f)));
      model = glm::translate(glm::mat4(1.0f), position) * glm::mat4(orientation) * glm::scale(glm::mat4(1.0f), scale);
      features.setModelMatrix(model);
    }
  };

  // Whether the call raised the counter, which is to happen exactly when it changes the features
  template <typename F>
  void checkCounted(Object& object,
                    const bool counted,
                    const std::string& name,
                    F&& set)
  {
    const uint32_t features = object.features.get();
    const uint64_t changes = vke::TraceFeatures::getChanges();

    set(object);

    check((object.features.get() != features) == counted, name + ": features");
    check(vke::TraceFeatures::getChanges() == changes + (counted ? 1 : 0), name + ": counter");
  }

  void checkSetters()
  {
    Object object;

    const auto refractivity = [&](const float value, const bool counted) {
      checkCounted(object, counted, "refractivity " + std::to_string(value),
                   [value](Object& o) { o.setRefractivity(value); });
    };
    const auto reflectivity = [&](const float value, const bool counted) {
      checkCounted(object, counted, "reflectivity " + std::to_string(value),
                   [value](Object& o) { o.setReflectivity(value); });
    };
    const auto cutoff = [&](const float value, const bool counted) {
      checkCounted(object, counted, "cutoff " + std::to_string(value),
                   [value](Object& o) { o.setAlphaCutoff(value); });
    };
    const auto twoSided = [&](const bool value, const bool counted) {
      checkCounted(object, counted, "two sided " + std::to_string(value),
                   [value](Object& o) { o.setTwoSided(value); });
    };

    refractivity(0.0f, false);
    refractivity(0.5f, true);
    refractivity(0.7f, false);
    refractivity(s_nan, true);
    refractivity(-1.0f, false);

    reflectivity(0.5f, false);
    reflectivity(1.0f, false);
    reflectivity(1.5f, true);
    reflectivity(-1.0f, false);
    reflectivity(s_nan, false);
    reflectivity(0.0f, true);
    reflectivity(s_nan, true);
    reflectivity(s_nan, false);

    cutoff(0.0f, false);
    cutoff(0.5f, true);
    cutoff(0.7f, false);
    cutoff(0.0f, true);

    twoSided(false, false);
    twoSided(true, true);
    twoSided(true, false);
  }

  void checkTransforms()
  {
    Object object;

    const auto place = [&](const glm::vec3 position, const glm::vec3 scale, const float angle, const bool counted) {
      checkCounted(object, counted, "transform with x scale " + std::to_string(scale.x),
                   [&](Object& o) { o.place(position, scale, angle); });
    };

    place({ 1.0f, 2.0f, 3.0f }, glm::vec3(1.0f), 0.0f, false);
    place({ 1.0f, 2.0f, 3.0f }, glm::vec3(2.0f), 1.0f, false);
    place({}, { -1.0f, 1.0f, 1.0f }, 1.0f, true);
    place({ 4.0f, 0.0f, 0.0f }, { -2.0f, 1.0f, 1.0f }, 2.5f, false);
    place({}, { -1.0f, -1.0f, 1.0f }, 0.0f, true);
    place({}, glm::vec3(-1.0f), 0.0f, true);
    place({}, glm::vec3(1.0f), 0.0f, true);
  }

  // Object above stands for RenderObject, whose setters need a device, so its source is read for the same calls
  void checkRenderObjectTells()
  {
    std::ifstream file(VKE_RENDER_OBJECT);
    const std::string source { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };

    const auto tells = [&source](const std::string& function, const std::string& call) {
      const size_t at = source.find("void RenderObject::" + function + "(");
      const bool found = at != std::string::npos &&
        source.substr(at, source.find("\n  }", at) - at).find("m_traceFeatures." + call) != std::string::npos;

      check(found, "RenderObject::" + function + " tells its features");
    };

    tells("setReflectivity", "setReflectivity(reflectivity)");
    tells("setRefractivity", "setRefractivity(refractivity)");
    tells("setTwoSided", "setTwoSided(twoSided)");
    tells("setAlphaCutoff", "setAlphaCutoff(alphaCutoff)");
    tells("updateModelMatrix", "setModelMatrix(m_modelMatrix)");
    tells("setModelMatrix", "setModelMatrix(m_modelMatrix)");
  }

  constexpr size_t s_objectCount = 48;

  // Stand-ins for render objects, of which only the addresses are used
  std::array<char, s_objectCount> g_addresses {};

  vke::RenderObject* pointer(const size_t i)
  {
    return reinterpret_cast<vke::RenderObject*>(&g_addresses[i]);
  }

  size_t indexOf(const vke::RenderObject& object)
  {
    return static_cast<size_t>(reinterpret_cast<const char*>(&object) - g_addresses.data());
  }

  constexpr std::array s_pipelines { vke::PipelineType::object, vke::PipelineType::object, vke::PipelineType::curtain,
                                     vke::PipelineType::texturedPlane, vke::PipelineType::cubeMap };

  // Random frames of batches and submissions over objects whose materials change in between
  class Script {
  public:
    explicit Script(const uint32_t seed)
      : m_random(seed), m_batches(3)
    {
      for (auto& batch : m_batches)
      {
        batch.batch = std::make_shared<vke::ObjectBatch>();
      }
    }

    void frame(const std::string& name)
    {
      // Still frames too, so that the kept part is used
      if (chance(3))
      {
        changeMaterials();
      }

      if (chance(4))
      {
        editBatch();
      }

      if (chance(5))
      {
        chooseOthers();
      }

      submit();
      summarize();
      checkAnswers(name);
    }

    // A finish that runs out of memory empties the lists and the kept part
    void failingFrame(const std::string& name)
    {
      editBatch();
      m_submitted.clear();
      addBatches();

      bool failed = false;
      failAllocation(0);

      try
      {
        static_cast<void>(m_submitted.finish(m_picks, false));
      }
      catch (const std::bad_alloc&)
      {
        failed = true;
      }

      failAllocation(-1);

      if (!failed)
      {
        return;
      }

      // Then a frame without batches, which builds nothing
      m_submitted.clear();
      m_picks.truncate(0);
      static_cast<void>(m_submitted.finish(m_picks, false));
      summarize();
      checkAnswers(name);
    }

    // What a still frame reads
    void checkStill(const std::string& name)
    {
      chooseOthers();
      submit();
      summarize();
      submit();
      m_reads = 0;
      summarizeWithoutAllocating();

      const size_t others = m_submitted.hasWidenedKeptViews()
        ? m_submitted.getTracedObjects().size()
        : m_submitted.getTracedObjects().size() - m_submitted.getKeptTracedCount();
      check(m_reads == others, name + ": a still frame reads only what follows the kept part");

      m_others.clear();
      submit();
      summarize();
      submit();
      m_reads = 0;
      summarizeWithoutAllocating();

      check(m_reads == 0, name + ": a still frame of batches reads no object");
      checkAnswers(name + ", still");
    }

  private:
    struct Batch {
      std::shared_ptr<vke::ObjectBatch> batch;
      std::vector<vke::ObjectBatch::Entry> entries;
    };

    // Throws if it allocates
    void summarizeWithoutAllocating()
    {
      failAllocation(0);
      summarize();
      failAllocation(-1);
    }

    size_t below(const size_t count) { return m_random() % count; }

    bool chance(const size_t oneIn) { return below(oneIn) == 0; }

    vke::ViewMask mask()
    {
      // Mostly a few, so that objects share them, and now and then any
      const std::array masks { vke::ViewMask::all(), vke::ViewMask::all(), vke::ViewMask::fromBits(1),
                               vke::ViewMask::fromBits(2), vke::ViewMask::fromBits(5), vke::ViewMask::none() };

      return chance(8) ? vke::ViewMask::fromBits(static_cast<uint32_t>(m_random()) & 0x3FFu) : masks[below(masks.size())];
    }

    void changeMaterials()
    {
      const std::array values { 0.0f, 0.0f, 0.0f, 0.5f, 1.0f, 2.0f, -1.0f, s_nan };

      for (size_t i = below(4); i > 0; --i)
      {
        Object& object = m_objects[below(s_objectCount)];

        switch (below(5))
        {
          case 0: object.setReflectivity(values[below(values.size())]); break;
          case 1: object.setRefractivity(values[below(values.size())]); break;
          case 2: object.setTwoSided(chance(2)); break;
          case 3: object.setAlphaCutoff(chance(2) ? 0.0f : 0.5f); break;
          default: object.place({}, { chance(2) ? -1.0f : 1.0f, 1.0f, 1.0f }, 0.5f); break;
        }
      }
    }

    vke::BatchedSubmission batched()
    {
      vke::BatchedSubmission submission;
      submission.object = std::shared_ptr<vke::RenderObject>(pointer(below(s_objectCount)), [](vke::RenderObject*) {});
      submission.pipelineType = s_pipelines[below(s_pipelines.size())];
      submission.viewMask = mask();

      return submission;
    }

    void editBatch()
    {
      Batch& batch = m_batches[below(m_batches.size())];

      if (!batch.entries.empty() && chance(3))
      {
        const size_t i = below(batch.entries.size());
        batch.batch->remove(batch.entries[i]);
        batch.entries.erase(batch.entries.begin() + static_cast<std::ptrdiff_t>(i));
        return;
      }

      for (size_t i = below(8); i > 0; --i)
      {
        batch.entries.push_back(batch.batch->add(batched()));
      }
    }

    void chooseOthers()
    {
      m_others.clear();

      for (size_t i = chance(2) ? 0 : below(12); i > 0; --i)
      {
        m_others.push_back({ .object = pointer(below(s_objectCount)),
                             .pipelineType = s_pipelines[below(s_pipelines.size())], .viewMask = mask() });
      }
    }

    void addBatches()
    {
      for (const Batch& batch : m_batches)
      {
        m_submitted.addBatch(batch.batch);
      }
    }

    void submit()
    {
      m_submitted.clear();
      addBatches();
      m_submitted.add(m_others, nullptr);
      static_cast<void>(m_submitted.finish(m_picks, false));
    }

    void summarize()
    {
      m_summary.update(m_submitted, vke::TraceFeatures::getChanges(),
                       [this](const vke::RenderObject& object) {
                         ++m_reads;
                         return m_objects[indexOf(object)].features.get();
                       });
    }

    // The scene's traced fields, from every traced object, as the renderer asked them
    [[nodiscard]] vke::RayQueryScene askEveryObject(const vke::ViewMask view) const
    {
      vke::RayQueryScene scene;

      for (size_t i = 0; i < m_submitted.getTracedObjects().size(); ++i)
      {
        const Object& object = m_objects[indexOf(*m_submitted.getTracedObjects()[i])];
        const float reflectivity = object.reflectivity;

        scene.alphaCutouts = scene.alphaCutouts ||
          vke::appliedAlphaCutoff(m_submitted.getTracedPipelineTypes()[i], object.alphaCutoff) > 0.0f;

        if (!m_submitted.getTracedViewMasks()[i].includes(view))
        {
          continue;
        }

        scene.refraction = scene.refraction || object.refractivity > 0.0f;
        scene.twoSidedObjects = scene.twoSidedObjects || object.twoSided;
        scene.mirroredObjects = scene.mirroredObjects || glm::determinant(glm::mat3(object.model)) < 0.0f;
        scene.reflectivityOutOfRange = scene.reflectivityOutOfRange || !(reflectivity >= 0.0f && reflectivity <= 1.0f);
      }

      return scene;
    }

    void checkAnswers(const std::string& name)
    {
      std::vector<vke::ViewMask> views;
      const size_t viewCount = 1 + below(10);

      for (uint32_t slot = 0; slot < viewCount; ++slot)
      {
        views.push_back(vke::ViewMask::fromSlot(slot));
      }

      bool refraction = false;
      bool twoSided = false;

      for (const vke::RenderObject* object : m_submitted.getTracedObjects())
      {
        refraction = refraction || m_objects[indexOf(*object)].refractivity > 0.0f;
        twoSided = twoSided || m_objects[indexOf(*object)].twoSided;
      }

      check(m_summary.hasAny(vke::s_traceRefractive) == refraction, name + ": any glass");
      check(m_summary.hasAny(vke::s_traceTwoSided) == twoSided, name + ": any two sided");
      check(m_summary.hasAny(vke::s_traceAlphaCutout) == askEveryObject(views[0]).alphaCutouts, name + ": any cutout");

      for (const vke::ViewMask view : views)
      {
        const vke::RayQueryScene expected = askEveryObject(view);
        vke::RayQueryScene scene;
        m_summary.describe(scene, view);

        check(scene.refraction == expected.refraction, name + ": refraction");
        check(scene.twoSidedObjects == expected.twoSidedObjects, name + ": two sided");
        check(scene.mirroredObjects == expected.mirroredObjects, name + ": mirrored");
        check(scene.reflectivityOutOfRange == expected.reflectivityOutOfRange, name + ": reflectivity");
        check(scene.alphaCutouts == expected.alphaCutouts, name + ": cutouts");
      }

      checkClasses(views, name);
    }

    void checkClasses(const std::vector<vke::ViewMask>& views,
                      const std::string& name)
    {
      const std::vector<vke::ViewMask> every(m_submitted.getTracedViewMasks().begin(),
                                             m_submitted.getTracedViewMasks().end());
      std::vector<vke::ViewMask> summarized;
      m_summary.appendViewMasks(summarized);

      std::vector<vke::ViewMask> lights;

      for (size_t i = below(5); i > 0; --i)
      {
        lights.push_back(mask());
      }

      vke::RayViewClasses expected;
      vke::RayViewClasses classes;
      check(classes.assign(views, summarized, lights) == expected.assign(views, every, lights), name + ": views exact");
      check(classes.areLightClassesExact() == expected.areLightClassesExact(), name + ": lights exact");
      check(classes.getInstanceBits() == expected.getInstanceBits(), name + ": instance bits");

      for (size_t v = 0; v < views.size(); ++v)
      {
        check(classes.getCullMask(v) == expected.getCullMask(v), name + ": view cull mask");
      }

      for (const vke::ViewMask light : lights)
      {
        check(classes.getShadowCullMask(light) == expected.getShadowCullMask(light), name + ": shadow cull mask");
      }

      for (const vke::ViewMask submission : every)
      {
        check(classes.getVisibility(submission) == expected.getVisibility(submission), name + ": visibility");
        check(classes.getCasterBits(submission) == expected.getCasterBits(submission), name + ": caster bits");
      }
    }

    std::mt19937 m_random;
    std::array<Object, s_objectCount> m_objects {};
    std::vector<Batch> m_batches;
    std::vector<vke::ObjectSubmission> m_others;
    vke::PickList m_picks;
    vke::SubmittedObjects m_submitted;
    vke::TracedSummary m_summary;
    size_t m_reads = 0;
  };

  void checkRandomFrames()
  {
    for (uint32_t seed = 0; seed < 100; ++seed)
    {
      Script script(seed);
      const std::string name = "seed " + std::to_string(seed);

      for (int frame = 0; frame < 60; ++frame)
      {
        script.frame(name + " frame " + std::to_string(frame));
      }

      script.checkStill(name);
      script.failingFrame(name + " after a failed finish");
    }
  }

} // namespace

int main()
{
  checkSetters();
  checkTransforms();
  checkRenderObjectTells();
  checkRandomFrames();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? 0 : 1;
}
