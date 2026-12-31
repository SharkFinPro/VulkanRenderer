// Headless checks of view masks: the mask type, the slot choice, the per-view draw lists, which casters shadow which
// lights, the ray tracing view classes and the instance mask constant shared with the shaders. No engine, no GPU: ctest runs this.
#include "source/components/renderingManager/ViewMask.h"
#include "source/components/renderingManager/renderer3D/DrawRun.h"
#include "source/components/renderingManager/renderer3D/RayViewClasses.h"
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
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

  void checkInstanceMaskConstant()
  {
    std::ifstream file(std::filesystem::path(VKE_RAY_TRACING_SHADERS) / "InstanceMasks.glsl");
    check(file.is_open(), "InstanceMasks.glsl is readable");

    const std::string declaration = "const uint shadowCasterMask = ";
    uint32_t value = 0;

    for (std::string line; std::getline(file, line);)
    {
      if (line.rfind(declaration, 0) == 0)
      {
        value = static_cast<uint32_t>(std::strtoul(line.c_str() + declaration.size(), nullptr, 0));
      }
    }

    check(value == vke::s_shadowCasterInstanceMask, "the shader's shadow caster mask equals the C++ constant");
    check((vke::s_shadowCasterInstanceMask & vke::s_allViewClassesMask) == 0u, "the shadow bit is not a view class bit");
    check((vke::s_shadowCasterInstanceMask | vke::s_allViewClassesMask) == 0xFFu, "the bits fill an instance mask");
    check(vke::s_viewClassCount == 7u, "seven view classes");
  }

} // namespace

int main()
{
  checkMask();
  checkChooseSlot();
  checkDrawLists();
  checkShadowRule();
  checkDefaultClasses();
  checkSeparateClasses();
  checkSharedClass();
  checkTooManyClasses();
  checkInstanceMaskConstant();

  std::cout << g_checks - g_failures << '/' << g_checks << " view mask checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
