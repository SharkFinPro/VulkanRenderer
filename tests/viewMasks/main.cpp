// Headless checks of view masks: the mask type, the slot choice, the per-view draw lists, which casters shadow which
// lights, the ray tracing view and light classes and the cull masks of the shaders' shadow rays. No engine, no GPU:
// ctest runs this.
#include "source/components/renderingManager/ViewMask.h"
#include "source/components/renderingManager/renderer3D/DrawRun.h"
#include "source/components/renderingManager/renderer3D/RayViewClasses.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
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

  using vke::ViewMask;

  void checkMask()
  {
    const ViewMask every;

    check(every == ViewMask::all(), "a default mask is every view");
    check(every.getBits() == ~0u, "every view is all 32 bits");

    bool includesEverySlot = true;

    for (uint32_t slot = 0; slot < ViewMask::s_maxViews; ++slot)
    {
      includesEverySlot = includesEverySlot && every.includes(ViewMask::fromSlot(slot));
    }

    check(includesEverySlot, "the default mask includes every slot");
    check(ViewMask::fromSlot(3).getBits() == 8u, "a slot is one bit");
    check(ViewMask::fromSlot(31).getBits() == 0x80000000u, "slot 31 is the top bit");
    check(ViewMask::fromSlot(2).includes(ViewMask::fromSlot(2)), "a slot includes itself");
    check(!ViewMask::fromSlot(2).includes(ViewMask::fromSlot(3)), "a slot does not include another");
    check(!ViewMask::none().includes(every), "none includes nothing");
    check(!every.includes(ViewMask::none()), "no view includes none");
    check(every.without(ViewMask::fromSlot(1)).includes(ViewMask::fromSlot(0)), "without keeps the other slots");
    check(!every.without(ViewMask::fromSlot(1)).includes(ViewMask::fromSlot(1)), "without drops the slot");
    check((ViewMask::fromSlot(0) | ViewMask::fromSlot(4)).getBits() == 17u, "| joins masks");

    ViewMask joined = ViewMask::none();
    joined |= ViewMask::fromSlot(5);
    joined |= ViewMask::fromSlot(6);

    check(joined.getBits() == 0x60u, "|= joins in place");
  }

  void checkChooseSlot()
  {
    check(vke::chooseViewSlot(0) == std::optional<uint32_t>{ 0 }, "the first view takes slot 0");
    check(vke::chooseViewSlot(0b1) == std::optional<uint32_t>{ 1 }, "the next takes slot 1");
    check(vke::chooseViewSlot(0b1011) == std::optional<uint32_t>{ 2 }, "the lowest gap is reused");
    check(vke::chooseViewSlot(0b110) == std::optional<uint32_t>{ 0 }, "a destroyed first view's slot is reused");
    check(vke::chooseViewSlot(0x7FFFFFFFu) == std::optional<uint32_t>{ 31 }, "the last slot can be taken");
    check(!vke::chooseViewSlot(~0u).has_value(), "no slot is left when all 32 are used");
  }

  // Stand-ins for models: buildDrawRuns only compares their addresses.
  std::array<int, 2> g_models {};

  const vke::Model* model(const int i)
  {
    return reinterpret_cast<const vke::Model*>(&g_models[static_cast<size_t>(i)]);
  }

  // The slots one view draws: the candidates whose mask includes the view, built into runs
  std::vector<uint32_t> drawnSlots(const std::array<ViewMask, 3>& masks,
                                   const ViewMask view,
                                   std::vector<vke::DrawRun>& runs)
  {
    std::vector<vke::DrawItem> items;

    for (uint32_t slot = 0; slot < masks.size(); ++slot)
    {
      if (masks[slot].includes(view))
      {
        items.push_back({ model(0), nullptr, 0, slot });
      }
    }

    std::array<uint32_t, 8> drawSlots {};

    const uint32_t end = vke::buildDrawRuns(items, drawSlots, 0, runs);

    return { drawSlots.begin(), drawSlots.begin() + end };
  }

  void checkDrawLists()
  {
    const ViewMask view0 = ViewMask::fromSlot(0);
    const ViewMask view1 = ViewMask::fromSlot(1);

    // Slot 0 is submitted to every view, slot 1 to view 0 only and slot 2 to view 1 only
    const std::array<ViewMask, 3> masks { ViewMask::all(), view0, view1 };

    std::vector<vke::DrawRun> runs0;
    std::vector<vke::DrawRun> runs1;

    const std::vector<uint32_t> slots0 = drawnSlots(masks, view0, runs0);
    const std::vector<uint32_t> slots1 = drawnSlots(masks, view1, runs1);

    check(slots0 == std::vector<uint32_t>({ 0, 1 }), "view 0 draws the default and its own submission");
    check(slots1 == std::vector<uint32_t>({ 0, 2 }), "view 1 draws the default and its own submission");
    check(runs0.size() == 1 && runs0[0].instanceCount == 2, "view 0's two draws are one run");
    check(runs1.size() == 1 && runs1[0].instanceCount == 2, "view 1's two draws are one run");

    const std::array<ViewMask, 3> masksWithoutView1 { ViewMask::all().without(view1), view1, view1 };

    std::vector<vke::DrawRun> runs;

    check(drawnSlots(masksWithoutView1, view0, runs) == std::vector<uint32_t>({ 0 }),
          "a mask without view 1 still draws in view 0");
    check(drawnSlots(masksWithoutView1, view1, runs) == std::vector<uint32_t>({ 1, 2 }),
          "a mask without view 1 does not draw in it");
  }

  void checkShadowRule()
  {
    const ViewMask view0 = ViewMask::fromSlot(0);
    const ViewMask view1 = ViewMask::fromSlot(1);

    // A default light is shadowed as without masks, by an object hidden from a view and by one in no view
    bool everyCaster = true;

    for (const ViewMask caster : { ViewMask::all(), view0, ViewMask::all().without(view1), ViewMask::none() })
    {
      everyCaster = everyCaster && vke::shadowsLight(caster, ViewMask::all());
    }

    check(everyCaster, "every caster shadows a light of the default mask");
    check(vke::shadowsLight(view0, view0) && vke::shadowsLight(ViewMask::all(), view0),
          "a caster that shares a view with a light shadows it");
    check(!vke::shadowsLight(view1, view0) && !vke::shadowsLight(ViewMask::none(), view0),
          "a caster that shares no view with a light does not shadow it");
    check(!vke::shadowsLight(view1, ViewMask::all().without(view1)),
          "a light left out of a view is not shadowed by what only that view draws");
  }

  std::vector<ViewMask> slotMasks(const uint32_t count)
  {
    std::vector<ViewMask> masks;

    for (uint32_t slot = 0; slot < count; ++slot)
    {
      masks.push_back(ViewMask::fromSlot(slot));
    }

    return masks;
  }

  std::string readSource(const std::filesystem::path& path)
  {
    std::ifstream file(path);
    std::stringstream contents;
    contents << file.rdbuf();

    return contents.str();
  }

  bool containsAny(const std::string& text,
                   const std::vector<std::string>& tokens)
  {
    return std::ranges::any_of(tokens, [&text](const std::string& token) {
      return text.find(token) != std::string::npos;
    });
  }

  // The block opened by the first brace after from
  std::string bracedAfter(const std::string& source,
                          const size_t from)
  {
    const size_t start = source.find('{', from);
    int depth = 0;

    for (size_t at = start; at < source.size(); ++at)
    {
      depth += source[at] == '{' ? 1 : (source[at] == '}' ? -1 : 0);

      if (depth == 0)
      {
        return source.substr(start, at - start + 1);
      }
    }

    return {};
  }

  bool isLightLoop(const std::string& header)
  {
    return containsAny(header, { "< numPointLights", "< numSpotLights", "< numDirectionalLights", "nextLight(",
                                 "nextHitLight(", "popLight(" });
  }

  // Adds a call of each function whose own body holds one of the tokens. A function starts in the first column
  // with its return type and name.
  void addFilteringFunctions(const std::vector<std::string>& sources,
                             std::vector<std::string>& filters)
  {
    const std::regex definition(R"((?:^|\n)\w+ (\w+)\([^;{]*\)\s*\{)");
    std::vector<std::string> calls;

    for (const std::string& source : sources)
    {
      for (std::sregex_iterator it(source.begin(), source.end(), definition), end; it != end; ++it)
      {
        const std::string name = (*it)[1].str();
        const size_t from = static_cast<size_t>(it->position(0));

        if (name != "main" && containsAny(bracedAfter(source, from), filters))
        {
          calls.push_back(name + "(");
        }
      }
    }

    filters.insert(filters.end(), calls.begin(), calls.end());
  }

  // The slots no view holds are in every mask made with without(), and must not make views out of them
  void checkLiveViews()
  {
    const ViewMask main = ViewMask::fromSlot(0);
    const ViewMask preview = ViewMask::fromSlot(1);
    const ViewMask live = main | preview;
    const ViewMask previewLight = ViewMask::all().without(main);
    const ViewMask mainObject = ViewMask::all().without(preview);

    check(!vke::shadowsLight(mainObject, vke::shadowMaskOf(previewLight, live)),
          "a caster hidden from the light's only live view does not shadow it");
    check(vke::shadowsLight(ViewMask::all(), vke::shadowMaskOf(previewLight, live)), "a default caster does");
    check(vke::shadowMaskOf(ViewMask::all(), live) == ViewMask::all(), "the default light mask is kept");
    check(vke::tracedShadowMask(previewLight, live, preview) == preview, "a traced light goes by its live views");
    check(!vke::tracedShadowMask(previewLight, live, main).has_value(),
          "a light of no rendered view takes no light class");
  }

  void checkSlotAndVolumeShadows()
  {
    const ViewMask main = ViewMask::fromSlot(0);
    const std::vector<ViewMask> casters { main, ViewMask::fromSlot(1) };

    check(vke::slotShadowsLight(casters, 0, main) && !vke::slotShadowsLight(casters, 1, main),
          "a slot shadows a light by its caster's mask");
    check(vke::slotShadowsLight({}, 0, ViewMask::all()), "and by no mask for the default light");
    check(vke::volumeShadowsLight(true, main, main), "a volume surface shadows a light of its view");
    check(!vke::volumeShadowsLight(true, casters[1], main), "and no other masked light");
    check(!vke::volumeShadowsLight(false, main, main), "nor any when it casts no shadows");
  }

  // Every shader loop over lights leaves out those of other views: by its walk, by a test of its own, or by the
  // function it calls for each light
  void checkLightLoops()
  {
    const std::filesystem::path shaders = std::filesystem::path(VKE_RAY_TRACING_SHADERS).parent_path();
    std::vector<std::string> sources;

    for (const auto& entry : std::filesystem::recursive_directory_iterator(shaders))
    {
      const std::string extension = entry.path().extension().string();

      if (entry.is_regular_file() && extension != ".md")
      {
        sources.push_back(readSource(entry.path()));
      }
    }

    std::vector<std::string> filters { "lightsView(", "litAtHit(", "VKE_FOLIAGE_LIT(" };
    addFilteringFunctions(sources, filters);

    int loops = 0;
    int unfiltered = 0;

    for (const std::string& source : sources)
    {
      for (size_t at = source.find("for ("); at != std::string::npos; at = source.find("for (", at + 1))
      {
        const std::string header = source.substr(at, source.find('\n', at) - at);

        // The walks' usage comments show their loops
        const bool commented = source.substr(source.rfind('\n', at) + 1, 2) == "//";

        if (commented || !isLightLoop(header))
        {
          continue;
        }

        ++loops;

        if (header.find("nextLight(") == std::string::npos && !containsAny(bracedAfter(source, at), filters))
        {
          ++unfiltered;
          std::cout << "unfiltered: " << header << '\n';
        }
      }
    }

    check(loops > 30, "the light loops are found");
    check(unfiltered == 0, "every light loop filters by view");
  }

  void checkDefaultClasses()
  {
    vke::RayViewClasses classes;

    const std::vector<ViewMask> views = slotMasks(3);
    const std::vector<ViewMask> everything(5, ViewMask::all());

    check(classes.assign(views, everything), "every submission at the default mask needs one class");

    check(classes.getCullMask(0) == 1u && classes.getCullMask(1) == 1u && classes.getCullMask(2) == 1u,
          "every view shares bit 0 when nothing tells them apart");
    check(classes.getVisibility(ViewMask::all()) == 1u, "a default submission is seen by that class");
    check(classes.getVisibility(ViewMask::none()) == 0u, "a submission in no view is seen by none");

    check(classes.assign(views, {}), "no submissions at all need one class");
    check(classes.getCullMask(2) == 1u, "views of an empty scene share a class");
  }

  void checkSeparateClasses()
  {
    vke::RayViewClasses classes;

    const std::vector<ViewMask> views = slotMasks(2);
    const std::vector<ViewMask> submissions { ViewMask::all(), views[0], ViewMask::all() };

    check(classes.assign(views, submissions), "two views need two classes");
    check(classes.getCullMask(0) != classes.getCullMask(1), "a submission masked to view 0 splits the views");
    check(classes.getVisibility(views[0]) == classes.getCullMask(0), "a view 0 submission is seen by view 0's class only");
    check(classes.getVisibility(views[1]) == classes.getCullMask(1), "a view 1 submission is seen by view 1's class only");
    check(classes.getVisibility(ViewMask::all()) == (classes.getCullMask(0) | classes.getCullMask(1)),
          "a default submission is seen by both classes");

    // A mask naming a view that is not rendered (its slot belongs to no view here) is seen by no class
    check(classes.getVisibility(ViewMask::fromSlot(9)) == 0u, "a mask that includes no rendered view is seen by none");
  }

  void checkSharedClass()
  {
    vke::RayViewClasses classes;

    const std::vector<ViewMask> views = slotMasks(3);
    const std::vector<ViewMask> submissions { views[0], ViewMask::all(), views[0] | views[1] | views[2] };

    check(classes.assign(views, submissions), "three views, two of them never told apart, need two classes");
    check(classes.getCullMask(1) == classes.getCullMask(2), "views 1 and 2 share a class");
    check(classes.getCullMask(0) != classes.getCullMask(1), "view 0 is told apart from them");
    check(classes.getVisibility(views[1] | views[2]) == classes.getCullMask(1), "their shared bit is set once");
  }

  void checkTooManyClasses()
  {
    vke::RayViewClasses classes;

    const std::vector<ViewMask> views = slotMasks(9);

    check(!classes.assign(views, views), "nine views told apart are more than seven classes");

    bool distinctUpToSeven = true;

    for (size_t v = 0; v < 7; ++v)
    {
      distinctUpToSeven = distinctUpToSeven && classes.getCullMask(v) == (1u << v);
    }

    check(distinctUpToSeven, "the first seven views keep a bit of their own");
    check(classes.getCullMask(6) == 0x40u && classes.getCullMask(7) == 0x40u && classes.getCullMask(8) == 0x40u,
          "views past the seventh class share bit 6");
    check(classes.getVisibility(views[8]) == 0x40u, "a submission of a view past the seventh is seen by the shared bit");
    check((classes.getVisibility(ViewMask::all()) & ~vke::s_allViewClassesMask) == 0u,
          "visibility stays within the seven class bits");
  }

  void checkDefaultLights()
  {
    vke::RayViewClasses classes;

    const std::vector<ViewMask> views = slotMasks(2);
    const std::vector<ViewMask> submissions { views[0], ViewMask::all() };
    const std::vector<ViewMask> lights { ViewMask::all(), ViewMask::all() };

    check(classes.assign(views, submissions, lights) && classes.areLightClassesExact(), "default lights are exact");
    check(classes.getShadowCullMask(ViewMask::all()) == 0x80u, "a default light's shadow rays carry bit 7 alone");
    check(classes.getCasterBits(views[0]) == 0x80u && classes.getCasterBits(ViewMask::all()) == 0x80u,
          "with default lights every caster has bit 7 and no other light bit");
    check(classes.getInstanceBits().lights == 0x80u && classes.getInstanceBits().views == 0x03u,
          "the instance bits in use are the two view classes and bit 7");
  }

  void checkLightClasses()
  {
    vke::RayViewClasses classes;

    const std::vector<ViewMask> views = slotMasks(3);
    const std::vector<ViewMask> submissions { views[0], views[1], ViewMask::all() };
    // Views 1 and 2 are told apart by the submissions, and view 2 has no submission of its own
    const std::vector<ViewMask> lights { ViewMask::all(), views[0], views[1], views[0], views[0] | views[2] };

    check(classes.assign(views, submissions, lights) && classes.areLightClassesExact(), "three light classes fit");

    const uint32_t main = classes.getShadowCullMask(views[0]);
    const uint32_t preview = classes.getShadowCullMask(views[1]);

    check(classes.getShadowCullMask(ViewMask::all()) == 0x80u, "the default light keeps bit 7");
    check(main == 0x40u && preview == 0x20u, "light classes take bits from 7 down");
    check(classes.getShadowCullMask(views[0] | views[2]) == main,
          "lights the same casters shadow share a class");
    check(classes.getCasterBits(views[0]) == (0x80u | main), "a view 0 caster shadows view 0's and default lights");
    check(classes.getCasterBits(views[1]) == (0x80u | preview), "a view 1 caster does not shadow view 0's light");
    check(classes.getCasterBits(ViewMask::all()) == (0x80u | main | preview), "a default caster shadows every light");
    check((classes.getInstanceBits().lights & classes.getInstanceBits().views) == 0u,
          "no bit is both a view's and a light's");
  }

  void checkTooManyLightClasses()
  {
    vke::RayViewClasses classes;

    const std::vector<ViewMask> views = slotMasks(6);
    const std::vector<ViewMask> lights = slotMasks(4);

    // Six view classes leave bits 6 and 7, so one masked light keeps a bit of its own
    check(classes.assign(views, views, lights), "the views still have their classes");
    check(!classes.areLightClassesExact(), "four light classes do not fit in two bits");
    check(classes.getShadowCullMask(lights[0]) == 0x40u, "the first masked light keeps a bit");
    check(classes.getShadowCullMask(lights[1]) == 0x80u && classes.getShadowCullMask(lights[3]) == 0x80u,
          "the rest share the bit every caster has");
    check(classes.getCasterBits(lights[0]) == 0xC0u && classes.getCasterBits(views[5]) == 0x80u,
          "so every caster shadows them");
    check((classes.getInstanceBits().lights & classes.getInstanceBits().views) == 0u,
          "overflow takes no view bit");

    check(classes.assign(slotMasks(7), slotMasks(7), lights) && classes.getShadowCullMask(lights[0]) == 0x80u,
          "seven view classes leave only bit 7");
  }

  void checkMaskedShadowRays()
  {
    vke::RayViewClasses classes;

    const std::vector<ViewMask> views = slotMasks(2);
    const std::vector<ViewMask> defaults { ViewMask::all() };

    check(classes.assign(views, views, defaults) && !classes.hasMaskedShadowRays(), "default lights trace with bit 7");
    check(classes.assign(views, views, std::vector<ViewMask> { views[0] }) && classes.hasMaskedShadowRays(),
          "a light with a class of its own does not");
  }

  void checkConstants()
  {
    check((vke::s_shadowCasterInstanceMask & vke::s_allViewClassesMask) == 0u, "the shadow bit is not a view class bit");
    check((vke::s_shadowCasterInstanceMask | vke::s_allViewClassesMask) == 0xFFu, "the bits fill an instance mask");
    check(vke::s_viewClassCount == 7u, "seven view classes");
  }

  // The shaders trace every shadow ray with the light's own cull mask
  void checkShadowRays()
  {
    for (const char* name : { "ShadowRay.glsl", "volume.rchit" })
    {
      const std::string source = readSource(std::filesystem::path(VKE_RAY_TRACING_SHADERS) / name);
      const std::string trace = name == std::string("volume.rchit") ? "traceRayEXT(" : "rayQueryInitializeEXT(";
      int rays = 0;

      for (size_t at = source.find(trace); at != std::string::npos; at = source.find(trace, at + 1))
      {
        ++rays;
        check(source.substr(at, source.find(';', at) - at).find("cullMask,") != std::string::npos,
              "a shadow ray carries the light's cull mask");
      }

      check(rays > 0, "the shadow rays are found");
    }
  }

} // namespace

int main()
{
  checkMask();
  checkChooseSlot();
  checkDrawLists();
  checkShadowRule();
  checkLiveViews();
  checkSlotAndVolumeShadows();
  checkLightLoops();
  checkDefaultClasses();
  checkSeparateClasses();
  checkSharedClass();
  checkTooManyClasses();
  checkDefaultLights();
  checkLightClasses();
  checkTooManyLightClasses();
  checkMaskedShadowRays();
  checkConstants();
  checkShadowRays();

  std::cout << g_checks - g_failures << '/' << g_checks << " view mask checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
