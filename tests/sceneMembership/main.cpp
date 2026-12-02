// Headless checks of SceneMembership, which decides whether a submission enters the shadow maps and the ray traced TLAS.
// No engine, no GPU: ctest runs this.
#include "source/components/renderingManager/renderer3D/SceneMembership.h"
#include <iostream>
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

  int g_objects[4096];

  void checkViewOnlyNeverEnters()
  {
    vke::SceneMembership membership;

    check(!membership.admit(&g_objects[0], true), "a view-only submission is not a scene entry");
    check(!membership.admit(&g_objects[0], true), "a second view-only submission is not one either");
  }

  void checkSceneEntersOnce()
  {
    vke::SceneMembership membership;

    check(membership.admit(&g_objects[0], false), "the first scene submission is the entry");
    check(!membership.admit(&g_objects[0], false), "a second scene submission of the object is not");
    check(membership.admit(&g_objects[1], false), "another object is its own entry");
  }

  void checkViewOnlyDoesNotClaim()
  {
    vke::SceneMembership membership;

    check(!membership.admit(&g_objects[0], true), "view-only first: not an entry");
    check(membership.admit(&g_objects[0], false), "a scene submission after a view-only one is still the entry");
    check(!membership.admit(&g_objects[0], true), "view-only after the entry: not an entry");
    check(!membership.admit(&g_objects[0], false), "and a further scene submission is not");
  }

  void checkClearStartsAFrame()
  {
    vke::SceneMembership membership;

    check(membership.admit(&g_objects[0], false), "entry in the first frame");

    membership.clear();

    check(membership.admit(&g_objects[0], false), "entry again in the next frame");
    check(!membership.admit(&g_objects[0], false), "but still only once");
  }

  void checkManyObjectsAcrossGrowth()
  {
    vke::SceneMembership membership;

    for (int frame = 0; frame < 3; ++frame)
    {
      membership.clear();

      std::vector<int> entries(4096, 0);

      // Twice each, so growth and probing happen with duplicates in flight
      for (int pass = 0; pass < 2; ++pass)
      {
        for (int i = 0; i < 4096; ++i)
        {
          entries[static_cast<size_t>(i)] += membership.admit(&g_objects[i], false) ? 1 : 0;
        }
      }

      bool allOnce = true;

      for (const int count : entries)
      {
        allOnce = allOnce && count == 1;
      }

      check(allOnce, "every object is an entry exactly once across table growth and frames");
    }
  }

} // namespace

int main()
{
  checkViewOnlyNeverEnters();
  checkSceneEntersOnce();
  checkViewOnlyDoesNotClaim();
  checkClearStartsAFrame();
  checkManyObjectsAcrossGrowth();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? 0 : 1;
}
