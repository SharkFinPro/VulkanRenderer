// Headless checks of SubmittedObjects, the renderer's arrays of the frame's object submissions: submitting in one
// call, one by one or in several calls gives the same, a list kept from frame to frame gives what a naive one does, and
// the lists kept of retained batches (ObjectBatch) give what submitting everything afresh does. No engine, no GPU:
// ctest runs this.
#include "Allocations.h"
#include "components/renderingManager/renderer3D/DrawRun.h"
#include "components/renderingManager/renderer3D/ObjectBatch.h"
#include "components/renderingManager/renderer3D/SubmittedObjects.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <new>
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
    std::vector<uint32_t> tracedIndices;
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
      .tracedIndices = copyOf<uint32_t>(submitted.getTracedIndices()),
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
      result.tracedIndices.push_back(result.inScene.back() != 0
        ? static_cast<uint32_t>(result.traced.size() - 1)
        : vke::SubmittedObjects::s_untraced);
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

  // A share of each stand-in object, so that who holds one can be counted
  std::array<std::shared_ptr<int>, s_objectCount> g_owners = [] {
    std::array<std::shared_ptr<int>, s_objectCount> owners;

    for (std::shared_ptr<int>& owner : owners)
    {
      owner = std::make_shared<int>(0);
    }

    return owners;
  }();

  std::shared_ptr<vke::RenderObject> shared(const size_t i)
  {
    return std::shared_ptr<vke::RenderObject>(g_owners[i], object(i));
  }

  // The shares of an object beyond the test's own
  long sharesOf(const size_t i)
  {
    return g_owners[i].use_count() - 1;
  }

  // An entry of a batch as the batch must hold it
  struct Kept {
    vke::ObjectBatch::Entry entry {};
    Item item {};
    std::shared_ptr<bool> flag {};
  };

  vke::BatchedSubmission batched(const Item& item,
                                 bool* flag)
  {
    return { .object = shared(item.object), .pipelineType = item.type, .viewMask = item.mask,
             .pickable = item.pickable, .mousePicked = flag,
             .parameters = item.parameters ? &*item.parameters : nullptr };
  }

  struct Batch {
    std::shared_ptr<vke::ObjectBatch> batch = std::make_shared<vke::ObjectBatch>();
    std::vector<Kept> kept;

    void add(const std::vector<Item>& items)
    {
      std::vector<vke::BatchedSubmission> submissions;
      std::vector<std::shared_ptr<bool>> flags;

      for (const Item& item : items)
      {
        flags.push_back(item.flagged ? std::make_shared<bool>(false) : nullptr);
        submissions.push_back(batched(item, flags.back().get()));
      }

      const std::vector<vke::ObjectBatch::Entry> entries = batch->add(submissions);

      for (size_t i = 0; i < items.size(); ++i)
      {
        kept.push_back({ entries[i], items[i], flags[i] });
      }
    }

    void update(const size_t i,
                const Item& item)
    {
      kept[i].item = item;
      kept[i].flag = item.flagged ? std::make_shared<bool>(false) : nullptr;
      batch->update(kept[i].entry, batched(item, kept[i].flag.get()));
    }

    void remove(const size_t i)
    {
      batch->remove(kept[i].entry);
      kept.erase(kept.begin() + static_cast<std::ptrdiff_t>(i));
    }

    // What the entries are as plain submissions
    [[nodiscard]] std::vector<vke::ObjectSubmission> plain() const
    {
      std::vector<vke::ObjectSubmission> list;

      for (const Kept& entry : kept)
      {
        list.push_back({ .object = object(entry.item.object), .pipelineType = entry.item.type,
                         .viewMask = entry.item.mask, .pickable = entry.item.pickable,
                         .mousePicked = entry.flag.get(),
                         .parameters = entry.item.parameters ? &*entry.item.parameters : nullptr });
      }

      return list;
    }
  };

  // One frame of an application that draws batches, submissions of its own and volume surfaces
  struct BatchFrame {
    // Which batches, in the order submitted
    std::vector<size_t> batches;
    Frame others;
    // Which call comes next: a batch, another submission or a pickable volume surface
    std::vector<int> calls;
    bool picking = true;
  };

  constexpr int s_batchCall = 0;
  constexpr int s_otherCall = 1;
  constexpr int s_volumeCall = 2;

  // Stand-ins for volume surfaces, of which only the addresses are used
  std::array<int, 4> g_volumes {};

  // The renderer's part in a frame: the lists, the picking ids and those of the volume surfaces
  struct Frameful {
    vke::SubmittedObjects submitted;
    vke::PickList picks;
    std::vector<uint32_t> volumeIds;

    // Makes the frame's calls, then finishes the lists. The other submissions between two of another kind go in one
    // call, as through renderObjects.
    void draw(const BatchFrame& frame,
              const std::vector<Batch>& batches,
              const Submissions& others,
              bool* volumeFlags)
    {
      size_t batch = 0;
      size_t other = 0;
      size_t added = 0;

      const auto addOthers = [&] {
        submitted.add(std::span(others.list).subspan(added, other - added), frame.picking ? &picks : nullptr);
        added = other;
      };

      for (const int call : frame.calls)
      {
        if (call == s_otherCall)
        {
          ++other;
          continue;
        }

        addOthers();

        if (call == s_batchCall)
        {
          submitted.addBatch(batches[frame.batches[batch++]].batch);
        }
        else
        {
          addVolume(frame.picking, volumeFlags);
        }
      }

      addOthers();

      const uint32_t shift = submitted.finish(picks, frame.picking);

      for (uint32_t& id : volumeIds)
      {
        id += id == 0 ? 0 : shift;
      }
    }

    // The same calls with the batches' entries submitted afresh, ahead of the rest
    void drawAfresh(const BatchFrame& frame,
                    const std::vector<Batch>& batches,
                    const Submissions& others,
                    bool* volumeFlags)
    {
      for (const size_t batch : frame.batches)
      {
        submitted.add(batches[batch].plain(), frame.picking ? &picks : nullptr);
      }

      size_t other = 0;

      for (const int call : frame.calls)
      {
        if (call == s_otherCall)
        {
          submitted.add({ &others.list[other++], 1 }, frame.picking ? &picks : nullptr);
        }
        else if (call == s_volumeCall)
        {
          addVolume(frame.picking, volumeFlags);
        }
      }
    }

    void addVolume(const bool picking,
                   bool* volumeFlags)
    {
      const size_t i = volumeIds.size();
      volumeIds.push_back(picking ? picks.add(vke::PickList::s_noSlot, &volumeFlags[i], &g_volumes[i]) : 0);
    }

    void end()
    {
      submitted.clear();
      picks.truncate(submitted.getBatchPickCount());
      volumeIds.clear();
    }
  };

  // Which flags picking each object and volume surface sets
  std::vector<bool> flagsSet(const vke::PickList& picks,
                             const std::vector<bool*>& flags)
  {
    std::vector<const void*> targets;

    for (size_t i = 0; i < s_objectCount; ++i)
    {
      targets.push_back(object(i));
    }

    for (const int& volume : g_volumes)
    {
      targets.push_back(&volume);
    }

    std::vector<bool> set;

    for (const void* target : targets)
    {
      for (bool* const flag : flags)
      {
        *flag = false;
      }

      picks.flag(target);

      for (bool* const flag : flags)
      {
        set.push_back(*flag);
      }
    }

    return set;
  }

  // Random batches and frames from a fixed seed
  class BatchScript {
  public:
    explicit BatchScript(const uint32_t seed)
      : m_random(seed)
    {}

    std::vector<Batch> batches = std::vector<Batch>(3);
    BatchFrame frame;

    // Mostly the last frame again
    void advance()
    {
      if (below(2) == 0)
      {
        editBatches();
      }

      if (below(4) == 0)
      {
        chooseBatches();
      }

      if (below(4) == 0)
      {
        editOthers();
      }

      frame.picking = below(6) == 0 ? !frame.picking : frame.picking;

      if (below(3) == 0)
      {
        chooseCalls();
      }

      matchCalls();
    }

    size_t below(const size_t limit) { return static_cast<size_t>(m_random()) % limit; }

  private:
    // The batches' objects overlap the others' now and then
    Item item(const size_t first)
    {
      using enum vke::PipelineType;
      constexpr std::array types { object, object, texturedPlane, snake, curtain, ellipticalDots };

      Item result { .object = below(8) == 0 ? below(s_objectCount) : first + below(20), .type = types[below(types.size())],
                    .mask = below(2) == 0 ? vke::ViewMask {} : vke::ViewMask::fromSlot(static_cast<uint32_t>(below(3))),
                    .pickable = below(3) == 0, .flagged = below(6) == 0 };

      if (result.type == snake && below(2) == 0)
      {
        result.parameters = wiggle(static_cast<int>(below(3)));
      }

      return result;
    }

    void editBatches()
    {
      Batch& batch = batches[below(batches.size())];

      switch (below(8))
      {
        case 0:
          batch.batch->clear();
          batch.kept.clear();
          return;
        case 1:
        case 2:
          while (!batch.kept.empty() && below(4) != 0)
          {
            batch.remove(below(batch.kept.size()));
          }

          return;
        case 3:
        case 4:
          if (!batch.kept.empty())
          {
            batch.update(below(batch.kept.size()), item(0));
          }

          return;
        default:
        {
          std::vector<Item> items(below(8));

          for (Item& added : items)
          {
            added = item(0);
          }

          batch.add(items);
        }
      }
    }

    void chooseBatches()
    {
      frame.batches.clear();

      for (size_t i = 0; i < batches.size(); ++i)
      {
        if (below(4) != 0)
        {
          frame.batches.insert(frame.batches.begin() + static_cast<std::ptrdiff_t>(below(frame.batches.size() + 1)), i);
        }
      }
    }

    // Long runs of equal submissions, which are appended together once they repeat, with a few others
    void editOthers()
    {
      if (frame.others.empty() || below(4) == 0)
      {
        frame.others.clear();
        addRun(frame.others, 32, below(24), { .pickable = below(2) == 0 });
      }

      for (size_t change = below(3); change > 0 && !frame.others.empty(); --change)
      {
        frame.others[below(frame.others.size())] = item(below(2) == 0 ? 0 : 40);
      }

      if (below(4) == 0)
      {
        frame.others.push_back(item(40));
      }
    }

    void chooseCalls()
    {
      frame.calls.assign(below(3), s_volumeCall);
      frame.calls.resize(frame.calls.size() + frame.others.size(), s_otherCall);
      std::ranges::shuffle(frame.calls, m_random);
    }

    // As many calls of each kind as there is to submit, with what is new at a random place
    void matchCalls()
    {
      matchCalls(s_batchCall, frame.batches.size());
      matchCalls(s_otherCall, frame.others.size());
    }

    void matchCalls(const int kind,
                    const size_t count)
    {
      size_t have = static_cast<size_t>(std::ranges::count(frame.calls, kind));

      for (; have > count; --have)
      {
        frame.calls.erase(std::ranges::find(frame.calls, kind));
      }

      for (; have < count; ++have)
      {
        frame.calls.insert(frame.calls.begin() + static_cast<std::ptrdiff_t>(below(frame.calls.size() + 1)), kind);
      }
    }

    std::minstd_rand m_random;
  };

  // What finish has to build anew for, worked out from the outside
  struct Built {
    std::vector<uint64_t> revisions;
    bool picking = false;

    [[nodiscard]] bool isStale(const BatchFrame& frame,
                               const std::vector<Batch>& batches)
    {
      std::vector<uint64_t> now;

      for (const size_t batch : frame.batches)
      {
        now.push_back(batches[batch].batch->getRevision());
      }

      if (now == revisions && (now.empty() || picking == frame.picking))
      {
        return false;
      }

      revisions = std::move(now);
      picking = frame.picking;

      return true;
    }
  };

  void checkBatchFrame(Frameful& renderer,
                       const BatchScript& script,
                       const std::string& name)
  {
    const BatchFrame& frame = script.frame;
    const Submissions others(frame.others);
    std::array<bool, 4> volumeFlags {};
    std::vector<bool*> flags;

    for (size_t i = 0; i < frame.others.size(); ++i)
    {
      if (frame.others[i].flagged)
      {
        flags.push_back(&others.flags[i]);
      }
    }

    for (const size_t batch : frame.batches)
    {
      for (const Kept& entry : script.batches[batch].kept)
      {
        if (entry.flag)
        {
          *entry.flag = true;
          flags.push_back(entry.flag.get());
        }
      }
    }

    renderer.draw(frame, script.batches, others, volumeFlags.data());

    check(std::ranges::none_of(flags, [](const bool* flag) { return *flag; }), name + ": flags read false");

    Frameful afresh;
    afresh.drawAfresh(frame, script.batches, others, volumeFlags.data());

    check(resultOf(renderer.submitted, renderer.picks) == resultOf(afresh.submitted, afresh.picks), name);

    const auto kept = renderer.submitted.getTracedIndices().first(renderer.submitted.getKeptCount());
    check(static_cast<size_t>(std::ranges::count_if(kept, [](const uint32_t index) {
      return index != vke::SubmittedObjects::s_untraced;
    })) == renderer.submitted.getKeptTracedCount(), name + ": the batches' traced count");

    check(renderer.volumeIds == afresh.volumeIds, name + ": volume surface ids");

    for (bool& flag : volumeFlags)
    {
      flags.push_back(&flag);
    }

    check(flagsSet(renderer.picks, flags) == flagsSet(afresh.picks, flags), name + ": pick flags");
  }

  void checkRandomBatches()
  {
    for (uint32_t seed = 1; seed <= 60; ++seed)
    {
      BatchScript script(seed);
      Frameful renderer;
      Built built;
      uint64_t rebuilds = 0;

      for (int i = 0; i < 60; ++i)
      {
        script.advance();

        const std::string name = "batches, seed " + std::to_string(seed) + " frame " + std::to_string(i);

        // A frame that is never rendered keeps what the last one had
        if (script.below(10) == 0)
        {
          for (const size_t batch : script.frame.batches)
          {
            renderer.submitted.addBatch(script.batches[batch].batch);
          }

          renderer.end();
          continue;
        }

        rebuilds += built.isStale(script.frame, script.batches) ? 1 : 0;
        checkBatchFrame(renderer, script, name);
        check(renderer.submitted.getRebuildCount() == rebuilds, name + ": the entries visited only when they changed");
        renderer.end();
      }
    }
  }

  // The submissions after the batches repeat the last frame's, or nearly, which appends them without looking each up
  void checkRepeatsAfterBatches()
  {
    std::vector<Batch> batches(1);
    batches[0].add({ { .object = 0 }, { .object = 1 } });

    const auto run = [](const size_t first) {
      Frame frame;
      addRun(frame, first, 20, {});

      return frame;
    };

    Frameful renderer;
    const auto draw = [&](const Frame& others, const std::string& name) {
      BatchFrame frame { .batches = { 0 }, .others = others, .calls = { s_batchCall } };
      frame.calls.resize(1 + others.size(), s_otherCall);

      const Submissions submissions(others);
      Frameful afresh;
      renderer.draw(frame, batches, submissions, nullptr);
      afresh.drawAfresh(frame, batches, submissions, nullptr);

      check(resultOf(renderer.submitted, renderer.picks) == resultOf(afresh.submitted, afresh.picks), name);
      renderer.end();
    };

    draw(run(32), "others after a batch");
    draw(run(32), "others repeated after a batch");
    // As far along the last list as the batch is long
    draw(run(34), "others shifted by the batch's size");
    draw(run(32), "others shifted back");

    batches[0].add({ { .object = 40 } });
    draw(run(32), "a batch takes one of the repeated others");
    draw(run(32), "others repeated after that");
  }

  bool changesRevision(const vke::ObjectBatch& batch,
                       const uint64_t before)
  {
    return batch.getRevision() != before;
  }

  bool rejects(const std::function<void()>& call)
  {
    try
    {
      call();
    }
    catch (const std::invalid_argument&)
    {
      return true;
    }

    return false;
  }

  void checkHandles()
  {
    vke::ObjectBatch batch;
    vke::ObjectBatch other;
    const auto first = batch.add(batched({ .object = 0 }, nullptr));
    const auto foreign = other.add(batched({ .object = 1 }, nullptr));

    batch.remove(first);
    const auto reused = batch.add(batched({ .object = 2 }, nullptr));

    check(reused.index == first.index, "a removed entry's place is used again");

    for (const auto& [name, entry] : { std::pair { "removed", first }, std::pair { "foreign", foreign },
                                       std::pair { "default", vke::ObjectBatch::Entry {} } })
    {
      const uint64_t before = batch.getRevision();
      // Clang before 16 lets no lambda capture a structured binding
      const vke::ObjectBatch::Entry refused = entry;

      check(rejects([&] { batch.remove(refused); }), std::string("remove refuses a handle that is ") + name);
      check(rejects([&] { batch.update(refused, batched({ .object = 3 }, nullptr)); }),
            std::string("update refuses a handle that is ") + name);
      check(!changesRevision(batch, before) && batch.size() == 1, std::string("unchanged by a handle that is ") + name);
    }

    batch.remove(reused);
    check(batch.size() == 0, "the reused place's handle works");
  }

  void checkRefused()
  {
    const auto batch = std::make_shared<vke::ObjectBatch>();
    const auto entry = batch->add(batched({ .object = 0 }, nullptr));
    const vke::PipelineParameters snake = wiggle(1);
    const vke::BatchedSubmission good = batched({ .object = 1 }, nullptr);
    const vke::BatchedSubmission null {};
    vke::BatchedSubmission wrongPipeline = good;
    wrongPipeline.pipelineType = vke::PipelineType::volumeSurface;
    vke::BatchedSubmission wrongParameters = good;
    wrongParameters.parameters = &snake;
    const uint64_t before = batch->getRevision();

    for (const vke::BatchedSubmission& bad : { null, wrongPipeline, wrongParameters })
    {
      const std::array submissions { good, bad };

      check(rejects([&] { batch->add(bad); }), "add refuses a bad submission");
      check(rejects([&] { batch->add(submissions); }), "add of many refuses a bad one after a good one");
      check(rejects([&] { batch->update(entry, bad); }), "update refuses a bad submission");
    }

    check(!changesRevision(*batch, before) && batch->size() == 1, "a refused call leaves the batch");

    vke::SubmittedObjects submitted;
    vke::PickList picks;
    submitted.addBatch(batch);
    submitted.finish(picks, false);

    check(indicesOf(submitted.getObjects()) == std::vector<size_t> { 0 } &&
            submitted.getPipelineTypes()[0] == vke::PipelineType::object,
          "a refused call leaves the entries");
  }

  void checkRevisions()
  {
    vke::ObjectBatch batch;
    vke::ObjectBatch other;
    uint64_t before = batch.getRevision();

    check(changesRevision(other, before), "batches start with different revisions");

    const auto entry = batch.add(batched({ .object = 0 }, nullptr));
    check(changesRevision(batch, before), "add changes the revision");

    before = batch.getRevision();
    batch.update(entry, batched({ .object = 0 }, nullptr));
    check(changesRevision(batch, before), "update changes the revision");

    before = batch.getRevision();
    batch.remove(entry);
    check(changesRevision(batch, before), "remove changes the revision");

    before = batch.getRevision();
    batch.clear();
    check(changesRevision(batch, before), "clear changes the revision");
  }

  void checkShares()
  {
    auto batch = std::make_shared<vke::ObjectBatch>();
    const auto first = batch->add(batched({ .object = 0 }, nullptr));
    static_cast<void>(batch->add(batched({ .object = 1 }, nullptr)));

    check(sharesOf(0) == 1 && sharesOf(1) == 1, "an entry holds a share");

    batch->update(first, batched({ .object = 2 }, nullptr));
    check(sharesOf(0) == 0 && sharesOf(2) == 1, "update lets the replaced object go");

    batch->remove(first);
    check(sharesOf(2) == 0, "remove lets the object go");

    batch->clear();
    check(sharesOf(1) == 0, "clear lets the objects go");

    const auto entry = batch->add(batched({ .object = 3 }, nullptr));
    vke::SubmittedObjects submitted;
    vke::PickList picks;

    submitted.addBatch(batch);
    submitted.finish(picks, false);
    batch->remove(entry);

    check(sharesOf(3) == 1, "the lists keep a share of what they name");

    submitted.clear();
    check(sharesOf(3) == 1, "also between frames");

    submitted.addBatch(batch);
    submitted.finish(picks, false);
    check(sharesOf(3) == 0, "until they are built without it");

    static_cast<void>(batch->add(batched({ .object = 4 }, nullptr)));
    submitted.addBatch(batch);
    submitted.finish(picks, false);
    batch.reset();
    check(sharesOf(4) == 2, "the frame keeps a batch the application drops");

    submitted.clear();
    check(sharesOf(4) == 1, "which the lists outlive");

    submitted = {};
    check(sharesOf(4) == 0, "emptying the list lets them go");
  }

} // namespace

namespace {

  // Draws two batches and other objects around a volume surface, and returns whether running out of memory stopped it
  bool drawShort(Frameful& renderer,
                 const std::vector<std::shared_ptr<vke::ObjectBatch>>& batches,
                 const Submissions& others,
                 const int failAfter)
  {
    for (const auto& batch : batches)
    {
      renderer.submitted.addBatch(batch);
    }

    renderer.submitted.add(others.list, &renderer.picks);

    try
    {
      failAllocation(failAfter);
      static_cast<void>(renderer.submitted.finish(renderer.picks, true));
      failAllocation(-1);
    }
    catch (const std::bad_alloc&)
    {
      return true;
    }

    return false;
  }

  bool picksAreInRange(const Frameful& renderer)
  {
    return std::ranges::all_of(renderer.picks.getSlots(), [&renderer](const uint32_t slot) {
      return slot < renderer.submitted.getObjects().size();
    });
  }

  std::shared_ptr<vke::ObjectBatch> batchOf(const size_t first,
                                            const size_t count)
  {
    const auto batch = std::make_shared<vke::ObjectBatch>();

    for (size_t i = first; i < first + count; ++i)
    {
      static_cast<void>(batch->add({ .object = shared(i), .pickable = true }));
    }

    return batch;
  }

#if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL > 0
  // Checked iterators allocate in functions that may not throw
  void checkShortMemory() {}
#else
  // Every allocation of a rebuild fails in turn: the frames after it must be as if it had not
  void checkShortMemory()
  {
    const auto first = batchOf(0, 10);
    const auto second = batchOf(10, 2);
    Frame rest = plain({ 20, 21, 22 });
    rest[1].pickable = true;
    const Submissions others(rest);

    // The frames after the failure: both batches, as before, or one of them
    const std::vector<std::vector<std::shared_ptr<vke::ObjectBatch>>> next { { first, second }, { first }, { second } };
    int failures = 0;

    for (const auto& batches : next)
    {
      Frameful fresh;
      check(!drawShort(fresh, batches, others, -1), "memory suffices without a failure");
      const Result expected = resultOf(fresh.submitted, fresh.picks);

      for (int failAfter = 0;; ++failAfter)
      {
        Frameful renderer;

        if (!drawShort(renderer, { first, second }, others, failAfter))
        {
          break;
        }

        ++failures;

        // A frame that is tried again before its lists were cleared
        static_cast<void>(renderer.submitted.finish(renderer.picks, true));
        check(picksAreInRange(renderer), "picks name slots of the lists after a failed rebuild");
        renderer.end();

        for (int frame = 0; frame < 2; ++frame)
        {
          static_cast<void>(drawShort(renderer, batches, others, -1));
          check(resultOf(renderer.submitted, renderer.picks) == expected,
                "lists after allocation " + std::to_string(failAfter) + " of a rebuild failed");
          renderer.end();
        }
      }
    }

    check(failures > 20, "a rebuild's allocations were made to fail");
  }
#endif

} // namespace

int main()
{
  checkWaysOfSubmitting();
  checkSequences();
  checkLongRuns();
  checkRandomSequences();
  checkWithoutPicking();
  checkValidation();
  checkRandomBatches();
  checkRepeatsAfterBatches();
  checkHandles();
  checkRefused();
  checkRevisions();
  checkShares();
  checkShortMemory();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? 0 : 1;
}
