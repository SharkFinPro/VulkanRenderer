// Headless checks of SubmittedObjects, the renderer's arrays of the frame's object submissions: submitting in one
// batch, one by one or in several batches gives the same, and a list kept from frame to frame gives what a naive one
// does. No engine, no GPU: ctest runs this.
#include "components/renderingManager/renderer3D/DrawRun.h"
#include "components/renderingManager/renderer3D/SubmittedObjects.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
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

  constexpr size_t s_objectCount = 64;

  // Stand-ins for objects, models and materials, of which only the addresses are used
  std::array<int, s_objectCount> g_objects {};
  std::array<int, 3> g_models {};
  std::array<int, 2> g_materials {};

  vke::RenderObject* object(const size_t i)
  {
    return reinterpret_cast<vke::RenderObject*>(&g_objects[i]);
  }

  size_t indexOf(const vke::RenderObject* submitted)
  {
    return static_cast<size_t>(reinterpret_cast<const int*>(submitted) - g_objects.data());
  }

  // A submission of a frame, with its flag and parameters by value, so that every way of submitting gets its own
  struct Item {
    size_t object = 0;
    vke::PipelineType type = vke::PipelineType::object;
    vke::ViewMask mask {};
    bool pickable = false;
    bool flagged = false;
    std::optional<vke::PipelineParameters> parameters {};
  };

  using Frame = std::vector<Item>;

  // The flags and submissions built from a frame
  struct Submissions {
    explicit Submissions(const Frame& frame)
      : flags(std::make_unique<bool[]>(frame.size()))
    {
      for (size_t i = 0; i < frame.size(); ++i)
      {
        const Item& item = frame[i];
        flags[i] = true;

        list.push_back({ .object = object(item.object), .pipelineType = item.type, .viewMask = item.mask,
                         .pickable = item.pickable, .mousePicked = item.flagged ? &flags[i] : nullptr,
                         .parameters = item.parameters ? &*item.parameters : nullptr });
      }
    }

    std::unique_ptr<bool[]> flags;
    std::vector<vke::ObjectSubmission> list;
  };

  // Everything the renderer reads of the submissions
  struct Result {
    std::vector<size_t> objects;
    std::vector<vke::PipelineType> types;
    std::vector<uint32_t> masks;
    std::vector<uint32_t> parameterIndices;
    std::vector<vke::PipelineParameters> parameters;
    std::vector<int> inScene;
    std::vector<uint32_t> pickIds;
    std::map<vke::PipelineType, std::vector<uint32_t>> slots;
    std::vector<size_t> traced;
    std::vector<uint32_t> tracedMasks;
    std::vector<vke::PipelineType> tracedTypes;
    uint32_t forwardViews = 0;
    bool duplicates = false;
    std::vector<uint32_t> pickSlots;

    bool operator==(const Result&) const = default;
  };

  template <typename T, typename Source>
  std::vector<T> copyOf(const Source& source)
  {
    return std::vector<T>(source.begin(), source.end());
  }

  std::vector<size_t> indicesOf(const std::span<vke::RenderObject* const> objects)
  {
    std::vector<size_t> indices;

    for (const vke::RenderObject* submitted : objects)
    {
      indices.push_back(indexOf(submitted));
    }

    return indices;
  }

  std::vector<uint32_t> bitsOf(const std::span<const vke::ViewMask> masks)
  {
    std::vector<uint32_t> bits;

    for (const vke::ViewMask mask : masks)
    {
      bits.push_back(mask.getBits());
    }

    return bits;
  }

  Result resultOf(const vke::SubmittedObjects& submitted,
                  const vke::PickList& picks)
  {
    Result result {
      .objects = indicesOf(submitted.getObjects()),
      .types = copyOf<vke::PipelineType>(submitted.getPipelineTypes()),
      .masks = bitsOf(submitted.getViewMasks()),
      .parameterIndices = copyOf<uint32_t>(submitted.getParameterIndices()),
      .inScene = copyOf<int>(submitted.getInScene()),
      .pickIds = copyOf<uint32_t>(submitted.getPickIds()),
      .traced = indicesOf(submitted.getTracedObjects()),
      .tracedMasks = bitsOf(submitted.getTracedViewMasks()),
      .tracedTypes = copyOf<vke::PipelineType>(submitted.getTracedPipelineTypes()),
      .forwardViews = submitted.getForwardSceneViews().getBits(),
      .duplicates = submitted.hasDuplicates(),
      .pickSlots = copyOf<uint32_t>(picks.getSlots())
    };

    for (uint32_t i = 0; i < submitted.getParameters().size(); ++i)
    {
      result.parameters.push_back(submitted.getParameters()[i]);
    }

    for (const auto& [type, slots] : submitted.getPipelineSlots())
    {
      if (!slots.empty())
      {
        result.slots[type] = slots;
      }
    }

    return result;
  }

  // What a frame must give, worked out the plain way
  class Reference {
  public:
    explicit Reference(const Frame& frame)
    {
      for (const Item& item : frame)
      {
        add(item);
      }

      for (uint32_t i = 0; i < m_parameters.size(); ++i)
      {
        result.parameters.push_back(m_parameters[i]);
      }
    }

    Result result { .forwardViews = 0 };

  private:
    void add(const Item& item)
    {
      const auto slot = static_cast<uint32_t>(result.objects.size());

      result.objects.push_back(item.object);
      result.types.push_back(item.type);
      result.masks.push_back(item.mask.getBits());
      result.parameterIndices.push_back(m_parameters.add(
        vke::resolvePipelineParameters(item.type, item.parameters.value_or(vke::PipelineParameters{}))));
      result.slots[item.type].push_back(slot);
      result.duplicates = !m_seen.insert(item.object).second || result.duplicates;
      result.inScene.push_back(vke::isViewOnlyPipeline(item.type) ? 0 : addToScene(item));
      result.pickIds.push_back(0);

      if (item.pickable || item.flagged)
      {
        result.pickSlots.push_back(slot);
        result.pickIds.back() = static_cast<uint32_t>(result.pickSlots.size());
      }
    }

    int addToScene(const Item& item)
    {
      if (!vke::gbufferPipelineFor(item.type))
      {
        result.forwardViews |= item.mask.getBits();
      }

      const auto [found, isEntry] = m_entries.try_emplace(item.object, result.traced.size());

      if (!isEntry)
      {
        result.tracedMasks[found->second] |= item.mask.getBits();

        return 0;
      }

      result.traced.push_back(item.object);
      result.tracedMasks.push_back(item.mask.getBits());
      result.tracedTypes.push_back(item.type);

      return 1;
    }

    vke::PipelineParameterList m_parameters;
    std::set<size_t> m_seen;
    std::map<size_t, size_t> m_entries;
  };

  // The draws of each pipeline's slots, grouped as the scene pass groups them
  using Runs = std::vector<std::tuple<vke::PipelineType, const vke::Model*, const vke::Material*, uint32_t, uint32_t,
                                      uint32_t, std::vector<uint32_t>>>;

  Runs drawRuns(const vke::SubmittedObjects& submitted)
  {
    Runs result;

    for (const auto& [type, slots] : submitted.getPipelineSlots())
    {
      std::vector<vke::DrawItem> items;

      for (const uint32_t slot : slots)
      {
        const size_t i = indexOf(submitted.getObjects()[slot]);

        items.push_back({ reinterpret_cast<const vke::Model*>(&g_models[i % g_models.size()]),
                          reinterpret_cast<const vke::Material*>(&g_materials[i % g_materials.size()]), 0, slot });
        items.back().parameters = submitted.getParameterIndices()[slot];
      }

      std::vector<uint32_t> drawSlots(items.size());
      std::vector<vke::DrawRun> runs;
      static_cast<void>(vke::buildDrawRuns(items, drawSlots, 0, runs));

      for (const vke::DrawRun& run : runs)
      {
        const auto first = drawSlots.begin() + run.firstInstance;

        result.emplace_back(type, run.model, run.material, run.parameters, run.firstInstance, run.instanceCount,
                            std::vector<uint32_t>(first, first + run.instanceCount));
      }
    }

    return result;
  }

  // Submits the frame in batches of at most batchSize, and returns the flags as add left them
  std::vector<bool> submit(vke::SubmittedObjects& submitted,
                           vke::PickList& picks,
                           const Submissions& submissions,
                           const size_t batchSize)
  {
    const std::span<const vke::ObjectSubmission> all(submissions.list);

    for (size_t first = 0; first < all.size(); first += batchSize)
    {
      submitted.add(all.subspan(first, std::min(batchSize, all.size() - first)), &picks);
    }

    return std::vector<bool>(submissions.flags.get(), submissions.flags.get() + all.size());
  }

  // Each flagged submission reads false once submitted, and picking an object sets the flags of its submissions alone
  void checkFlags(const Frame& frame,
                  const Submissions& submissions,
                  const vke::PickList& picks,
                  const std::string& name)
  {
    bool cleared = true;

    for (size_t i = 0; i < frame.size(); ++i)
    {
      cleared = cleared && submissions.flags[i] == !frame[i].flagged;
    }

    check(cleared, name + ": flags read false after submission");

    for (const Item& picked : frame)
    {
      picks.flag(object(picked.object));

      bool right = true;

      for (size_t i = 0; i < frame.size(); ++i)
      {
        right = right && submissions.flags[i] == (!frame[i].flagged || frame[i].object == picked.object);
        submissions.flags[i] = !frame[i].flagged;
      }

      check(right, name + ": a pick flags every submission of the object and no other");
    }
  }

  vke::PipelineParameters wiggle(const int value)
  {
    return vke::SnakeParameters { .wiggle = static_cast<float>(value) };
  }

  Frame plain(const std::vector<size_t>& objects)
  {
    Frame frame;

    for (const size_t i : objects)
    {
      frame.push_back({ .object = i });
    }

    return frame;
  }

  Frame mixedPipelines()
  {
    using enum vke::PipelineType;

    return {
      { .object = 0, .type = object }, { .object = 1, .type = texturedPlane }, { .object = 2, .type = object },
      { .object = 3, .type = snake }, { .object = 4, .type = curtain }, { .object = 5, .type = snake },
      { .object = 6, .type = snake, .parameters = wiggle(1) }, { .object = 7, .type = snake },
      { .object = 8, .type = snake, .parameters = vke::PipelineParameters{} },
      { .object = 9, .type = snake, .parameters = wiggle(1) }, { .object = 10, .type = ellipticalDots },
      { .object = 11, .type = texturedPlane }, { .object = 12, .type = object }
    };
  }

  // Equal parameters with more different ones between them than the list looks back over, so a cached index of the
  // default parameters would be wrong
  Frame manyParameters()
  {
    using enum vke::PipelineType;
    Frame frame { { .object = 0, .type = snake }, { .object = 1, .type = snake } };

    for (int i = 0; i < 20; ++i)
    {
      frame.push_back({ .object = static_cast<size_t>(i) + 2, .type = snake, .parameters = wiggle(i + 1) });
    }

    frame.push_back({ .object = 30, .type = snake });
    frame.push_back({ .object = 31, .type = object });

    for (int i = 0; i < 20; ++i)
    {
      frame.push_back({ .object = static_cast<size_t>(i) + 32, .type = curtain,
                        .parameters = vke::CurtainParameters { .period = static_cast<float>(i) } });
    }

    frame.push_back({ .object = 60, .type = snake });

    return frame;
  }

  Frame masksAndPicks()
  {
    const vke::ViewMask first = vke::ViewMask::fromSlot(0);
    const vke::ViewMask second = vke::ViewMask::fromSlot(1);

    return {
      { .object = 0, .mask = first, .pickable = true }, { .object = 1, .mask = second, .flagged = true },
      { .object = 2 }, { .object = 3, .pickable = true, .flagged = true },
      { .object = 1, .type = vke::PipelineType::cubeMap, .mask = first, .flagged = true },
      { .object = 4, .type = vke::PipelineType::curtain, .mask = second }
    };
  }

  Frame duplicates()
  {
    using enum vke::PipelineType;
    const vke::ViewMask first = vke::ViewMask::fromSlot(0);
    const vke::ViewMask second = vke::ViewMask::fromSlot(1);

    return {
      { .object = 0, .type = texturedPlane, .mask = first }, { .object = 1, .mask = first },
      { .object = 0, .mask = second, .pickable = true }, { .object = 1, .type = texturedPlane, .mask = second },
      { .object = 1, .type = ellipticalDots, .mask = second }, { .object = 2 }, { .object = 2 },
      { .object = 0, .type = texturedPlane }
    };
  }

  std::vector<std::pair<std::string, Frame>> frames()
  {
    return {
      { "one pipeline", plain({ 0, 1, 2, 3, 4, 5, 6, 7 }) },
      { "mixed pipelines", mixedPipelines() },
      { "many parameters", manyParameters() },
      { "masks and picks", masksAndPicks() },
      { "duplicates", duplicates() },
      { "empty", {} }
    };
  }

  void checkWaysOfSubmitting()
  {
    for (const auto& [name, frame] : frames())
    {
      const Result expected = Reference(frame).result;
      std::optional<Runs> batchRuns;

      for (const size_t batchSize : { size_t { 1000 }, size_t { 1 }, size_t { 3 } })
      {
        const std::string way = name + " in batches of " + std::to_string(batchSize);
        vke::SubmittedObjects submitted;
        vke::PickList picks;
        const Submissions submissions(frame);

        submit(submitted, picks, submissions, batchSize);

        check(resultOf(submitted, picks) == expected, way);
        checkFlags(frame, submissions, picks, way);

        // The map's iteration order, which is the draw order, is part of the runs' order
        batchRuns = batchRuns ? batchRuns : drawRuns(submitted);
        check(drawRuns(submitted) == *batchRuns, way + ": draw runs");
      }
    }
  }

  // Frames after one another on one list, each against the reference, so what is kept of the last list is exercised
  void checkSequence(const std::string& name,
                     const std::vector<Frame>& sequence)
  {
    for (const size_t batchSize : { size_t { 1000 }, size_t { 1 }, size_t { 3 } })
    {
      vke::SubmittedObjects submitted;
      vke::PickList picks;

      for (size_t i = 0; i < sequence.size(); ++i)
      {
        const Submissions submissions(sequence[i]);

        submit(submitted, picks, submissions, batchSize);

        check(resultOf(submitted, picks) == Reference(sequence[i]).result,
              name + " frame " + std::to_string(i) + " in batches of " + std::to_string(batchSize));

        submitted.clear();
        picks.clear();
      }
    }
  }

  void checkSequences()
  {
    const Frame base = plain({ 0, 1, 2, 3, 4 });
    const Frame doubled = plain({ 0, 1, 0, 2 });

    checkSequence("same list", { base, base, base });
    checkSequence("appended", { base, plain({ 0, 1, 2, 3, 4, 5 }), base });
    checkSequence("removed in the middle", { base, plain({ 0, 1, 3, 4 }), base });
    checkSequence("swapped", { base, plain({ 0, 3, 2, 1, 4 }), base });
    checkSequence("replaced", { base, plain({ 0, 1, 9, 3, 4 }), base });
    checkSequence("a duplicate appears and goes", { base, plain({ 0, 1, 2, 1, 4 }), base, base });
    checkSequence("a duplicate appended", { base, plain({ 0, 1, 2, 3, 4, 0 }), base });
    checkSequence("the same duplicates again", { doubled, doubled, doubled });
    checkSequence("empty between", { base, {}, {}, base });
    checkSequence("the table frames", { duplicates(), duplicates(), masksAndPicks(), mixedPipelines(),
                                        mixedPipelines(), manyParameters(), manyParameters(), duplicates() });

    Frame viewOnly = base;
    viewOnly[2].type = vke::PipelineType::texturedPlane;

    checkSequence("view-only in a repeated list", { viewOnly, viewOnly, base, viewOnly });
  }

  // The items of one run of equal submissions, the first at object first
  void addRun(Frame& frame,
              const size_t first,
              const size_t count,
              const Item& like,
              const uint32_t firstView = 0)
  {
    for (size_t i = 0; i < count; ++i)
    {
      frame.push_back(like);
      frame.back().object = first + i;
      frame.back().mask = vke::ViewMask::fromSlot(firstView + static_cast<uint32_t>(i % 3));
    }
  }

  // Runs long enough to be appended together once the list repeats
  Frame longRuns()
  {
    using enum vke::PipelineType;
    Frame frame;

    addRun(frame, 0, 12, { .type = object, .pickable = true });
    addRun(frame, 12, 9, { .type = texturedPlane, .pickable = true });
    addRun(frame, 21, 10, { .type = snake });
    addRun(frame, 31, 3, { .type = snake, .parameters = wiggle(4) });
    // In views no other forward submission is in
    addRun(frame, 34, 11, { .type = snake }, 3);
    addRun(frame, 45, 2, { .type = object, .flagged = true });
    addRun(frame, 47, 13, { .type = object });

    return frame;
  }

  void checkLongRuns()
  {
    const Frame base = longRuns();

    checkSequence("long runs", { base, base, base });

    for (const size_t changed : { size_t { 0 }, size_t { 5 }, size_t { 11 }, size_t { 12 }, size_t { 30 }, size_t { 59 } })
    {
      Frame replaced = base;
      replaced[changed].object = 62;

      Frame doubled = base;
      doubled[changed].object = changed == 0 ? 1 : 0;

      Frame removed = base;
      removed.erase(removed.begin() + static_cast<std::ptrdiff_t>(changed));

      Frame otherPipeline = base;
      otherPipeline[changed].type = vke::PipelineType::cubeMap;
      otherPipeline[changed].parameters.reset();

      checkSequence("long runs changed at " + std::to_string(changed),
                    { base, replaced, base, doubled, doubled, base, removed, removed, base, otherPipeline, base });
    }
  }

  // Frames that mostly repeat the last one, with changes of every kind at places a fixed seed picks
  void checkRandomSequences()
  {
    using enum vke::PipelineType;
    constexpr std::array types { object, texturedPlane, snake, ellipticalDots };

    std::minstd_rand random(1662);
    const auto below = [&random](const size_t limit) { return static_cast<size_t>(random()) % limit; };

    for (int sequence = 0; sequence < 40; ++sequence)
    {
      std::vector<Frame> frames { longRuns() };

      for (int i = 0; i < 12; ++i)
      {
        Frame frame = frames.back();

        for (size_t change = below(3); change > 0; --change)
        {
          Item& item = frame[below(frame.size())];
          item.object = below(3) == 0 ? below(s_objectCount) : item.object;
          item.type = below(3) == 0 ? types[below(types.size())] : item.type;
          item.pickable = below(2) == 0;
          item.flagged = below(4) == 0;
          item.parameters.reset();
        }

        frames.push_back(std::move(frame));
      }

      checkSequence("random sequence " + std::to_string(sequence), frames);
    }
  }

  void checkWithoutPicking()
  {
    const Frame frame = masksAndPicks();
    const Submissions submissions(frame);
    vke::SubmittedObjects submitted;

    submitted.add(submissions.list, nullptr);

    check(std::ranges::all_of(submitted.getPickIds(), [](const uint32_t id) { return id == 0; }),
          "without a pick list every id is 0");

    bool cleared = true;

    for (size_t i = 0; i < frame.size(); ++i)
    {
      cleared = cleared && submissions.flags[i] == !frame[i].flagged;
    }

    check(cleared, "without a pick list flags still read false");
  }

  bool refuses(const std::vector<vke::ObjectSubmission>& submissions)
  {
    try
    {
      vke::validateSubmissions(submissions, "call");
    }
    catch (const std::invalid_argument&)
    {
      return true;
    }

    return false;
  }

  void checkValidation()
  {
    const vke::ObjectSubmission good { .object = object(0) };
    const vke::PipelineParameters snake = wiggle(1);
    const vke::PipelineParameters none;

    check(!refuses({ good, good }), "good submissions pass");
    check(!refuses({ { .object = object(0), .pipelineType = vke::PipelineType::snake, .parameters = &snake } }),
          "the pipeline's own parameters pass");
    check(!refuses({ { .object = object(0), .parameters = &none } }), "no parameters pass");
    check(refuses({ good, {} }), "a null object after a good one is refused");
    check(refuses({ good, { .object = object(1), .pipelineType = vke::PipelineType::volumeSurface } }),
          "a pipeline that draws no object is refused");
    check(refuses({ good, { .object = object(1), .parameters = &snake } }), "another pipeline's parameters are refused");
  }

} // namespace

int main()
{
  checkWaysOfSubmitting();
  checkSequences();
  checkLongRuns();
  checkRandomSequences();
  checkWithoutPicking();
  checkValidation();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? 0 : 1;
}
