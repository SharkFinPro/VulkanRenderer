// Headless checks of ShutdownRegistry, the newest-first set behind LogicalDevice's shutdown of every DeviceObject. No
// engine, no GPU: ctest runs this.
#include "source/utilities/ShutdownRegistry.h"
#include <cstdint>
#include <iostream>
#include <string>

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

  struct Item {
    std::string name;
    uint64_t id = 0;
    int shutdowns = 0;
  };

  using Registry = vke::ShutdownRegistry<Item>;

  void checkOrder()
  {
    Registry registry;
    Item a { "a" }, b { "b" }, c { "c" };
    a.id = registry.add(&a);
    b.id = registry.add(&b);
    c.id = registry.add(&c);

    std::string order;

    registry.shutdownNewestFirst([&order, &registry](Item& item) {
      order += item.name;
      registry.remove(item.id);
    });

    check(order == "cba", "objects are shut down newest first");
    check(registry.empty(), "the registry is empty afterwards");
  }

  void checkRemovedWhileShuttingDown()
  {
    Registry registry;
    Item a { "a" }, b { "b" }, c { "c" };
    a.id = registry.add(&a);
    b.id = registry.add(&b);
    c.id = registry.add(&c);

    std::string order;

    // Shutting c down also takes b with it (b is built from c's parts, say), so b is not called
    registry.shutdownNewestFirst([&](Item& item) {
      order += item.name;
      registry.remove(item.id);

      if (item.name == "c")
      {
        registry.remove(b.id);
      }
    });

    check(order == "ca", "an object removed by another's shutdown is not shut down");
  }

  void checkForgottenUnregister()
  {
    Registry registry;
    Item a { "a" }, b { "b" };
    a.id = registry.add(&a);
    b.id = registry.add(&b);

    registry.shutdownNewestFirst([](Item& item) {
      ++item.shutdowns;
    });

    check(a.shutdowns == 1 && b.shutdowns == 1, "a shutdown that does not unregister still ends and runs once");
    check(registry.empty(), "such objects are removed");
  }

  void checkAddedWhileShuttingDown()
  {
    Registry registry;
    Item a { "a" }, late { "late" };
    a.id = registry.add(&a);

    std::string order;
    bool added = false;

    registry.shutdownNewestFirst([&](Item& item) {
      order += item.name + ' ';
      registry.remove(item.id);

      if (!added)
      {
        added = true;
        late.id = registry.add(&late);
      }
    });

    check(order == "a late ", "an object added during the shutdown is shut down too");
  }

  void checkEmptyAndUnknown()
  {
    Registry registry;

    check(registry.empty(), "a new registry is empty");

    check(!registry.remove(42), "removing an unknown id reports nothing removed");
    registry.shutdownNewestFirst([](Item&) {
      std::cout << "FAIL: called on an empty registry\n";
      ++g_failures;
    });

    Item a { "a" };
    a.id = registry.add(&a);
    check(!registry.remove(a.id + 1), "removing another id removes nothing");
    check(registry.remove(a.id), "removing a registered id reports it removed");
    check(!registry.remove(a.id), "removing it again reports nothing removed");

    check(registry.empty(), "removing twice or an unknown id is harmless");

    Item b { "b" };
    const uint64_t first = registry.add(&b);
    registry.remove(first);

    check(registry.add(&b) != first, "ids are not reused");
  }

} // namespace

int main()
{
  checkOrder();
  checkRemovedWhileShuttingDown();
  checkForgottenUnregister();
  checkAddedWhileShuttingDown();
  checkEmptyAndUnknown();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? 0 : 1;
}
