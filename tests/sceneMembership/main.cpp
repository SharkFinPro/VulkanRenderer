// Headless checks of SceneMembership, which decides whether a submission enters the shadow maps and the ray traced TLAS.
// No engine, no GPU: ctest runs this.
#include "source/components/renderingManager/renderer3D/SceneMembership.h"
#include <cstdint>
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

    check(!membership.admit(&g_objects[0], true).isEntry, "a view-only submission is not a scene entry");
    check(!membership.admit(&g_objects[0], true).isEntry, "a second view-only submission is not one either");
    check(membership.admit(&g_objects[0], true).entry == vke::SceneMembership::s_noEntry,
          "a view-only submission has no entry index");
  }

  void checkSceneEntersOnce()
  {
    vke::SceneMembership membership;

    check(membership.admit(&g_objects[0], false).isEntry, "the first scene submission is the entry");
    check(!membership.admit(&g_objects[0], false).isEntry, "a second scene submission of the object is not");
    check(membership.admit(&g_objects[1], false).isEntry, "another object is its own entry");
  }

  void checkViewOnlyDoesNotClaim()
  {
    vke::SceneMembership membership;

    check(!membership.admit(&g_objects[0], true).isEntry, "view-only first: not an entry");
    check(membership.admit(&g_objects[0], false).isEntry, "a scene submission after a view-only one is still the entry");
    check(!membership.admit(&g_objects[0], true).isEntry, "view-only after the entry: not an entry");
    check(!membership.admit(&g_objects[0], false).isEntry, "and a further scene submission is not");
  }

  void checkClearStartsAFrame()
  {
    vke::SceneMembership membership;

    check(membership.admit(&g_objects[0], false).isEntry, "entry in the first frame");

    membership.clear();

    check(membership.admit(&g_objects[0], false).isEntry, "entry again in the next frame");
    check(!membership.admit(&g_objects[0], false).isEntry, "but still only once");
  }

  void checkEntryIndex()
  {
    vke::SceneMembership membership;

    check(membership.admit(&g_objects[5], false).entry == 0, "the first entry is index 0");
    check(membership.admit(&g_objects[2], false).entry == 1, "entries are numbered in the order of first admission");
    check(membership.admit(&g_objects[5], false).entry == 0, "a later submission reports the object's entry");
    check(membership.admit(&g_objects[2], true).entry == vke::SceneMembership::s_noEntry,
          "a view-only submission of an entry's object still has no index");
    check(membership.admit(&g_objects[7], false).entry == 2, "a view-only submission does not take an index");

    membership.clear();

    check(membership.admit(&g_objects[2], false).entry == 0, "indices start again in the next frame");
  }

  void checkEntryIndexAcrossGrowth()
  {
    vke::SceneMembership membership;

    for (uint32_t i = 0; i < 40; ++i)
    {
      check(membership.admit(&g_objects[i], false).entry == i, "entries are numbered in order while the table grows");
    }

    bool kept = true;

    for (uint32_t i = 0; i < 40; ++i)
    {
      kept = kept && membership.admit(&g_objects[i], false).entry == i;
    }

    check(kept, "every object keeps its entry index after the table grew");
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
          entries[static_cast<size_t>(i)] += membership.admit(&g_objects[i], false).isEntry ? 1 : 0;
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

  void checkDuplicateSubmissions()
  {
    vke::SceneMembership membership;
    const int* a = &g_objects[0];
    const int* b = &g_objects[1];

    check(!membership.admit(a, false).again, "an object submitted once is no duplicate");
    check(!membership.admit(b, true).again, "nor is one submitted view-only");
    check(membership.admit(a, false).again, "an object submitted again is");
    check(membership.admit(a, true).again, "view-only after its entry too");

    const vke::SceneAdmission entry = membership.admit(b, false);

    check(entry.again && entry.isEntry && entry.entry == 1,
          "a scene submission after a view-only one is again, and the entry");

    membership.clear();

    check(!membership.admit(a, true).again, "an emptied set holds none");
    check(membership.admit(a, true).again, "a view-only submission is noted");

    membership.clear();
    membership.clear();

    check(!membership.admit(a, false).again, "emptying twice, as frames without submissions do, marks nothing");
  }

} // namespace

int main()
{
  checkViewOnlyNeverEnters();
  checkSceneEntersOnce();
  checkViewOnlyDoesNotClaim();
  checkClearStartsAFrame();
  checkEntryIndex();
  checkEntryIndexAcrossGrowth();
  checkManyObjectsAcrossGrowth();
  checkDuplicateSubmissions();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? 0 : 1;
}
