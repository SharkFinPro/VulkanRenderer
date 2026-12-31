// Headless checks of TextureSlots and rayTracingTextureCapacity, which decide how many textures the ray tracing array
// holds and which slot each traced texture gets. No engine, no GPU: ctest runs this.
#include "source/utilities/TextureSlots.h"
#include <array>
#include <cstdlib>
#include <iostream>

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

  // Stand-ins for textures: only their addresses are used.
  std::array<int, 9000> g_textures {};

  const void* texture(const size_t i)
  {
    return &g_textures[i];
  }

  vke::SamplerLimits limitsOf(const uint32_t value)
  {
    return { .perStageSamplers = value, .perStageSampledImages = value, .perSetSamplers = value,
             .perSetSampledImages = value };
  }

  void checkCapacity()
  {
    check(vke::rayTracingTextureCapacity(limitsOf(1048576)) == vke::s_rayTracingTextureCeiling,
          "large limits give the ceiling");
    check(vke::rayTracingTextureCapacity(limitsOf(1024)) == 1024 - vke::s_rayTracingSamplerReserve,
          "small limits leave the reserve for the other bindings");
    check(vke::rayTracingTextureCapacity(limitsOf(16)) == 1, "limits under the reserve still give one slot");
    check(vke::rayTracingTextureCapacity(limitsOf(0)) == 1, "zero limits still give one slot");

    auto limits = limitsOf(1048576);
    limits.perSetSampledImages = 1000;
    check(vke::rayTracingTextureCapacity(limits) == 1000 - vke::s_rayTracingSamplerReserve,
          "the smallest limit decides");
    limits = limitsOf(1048576);
    limits.perStageSamplers = 2000;
    check(vke::rayTracingTextureCapacity(limits) == 2000 - vke::s_rayTracingSamplerReserve,
          "each of the four limits counts");

    limits = limitsOf(1048576);
    limits.perSetSamplers = 2000;
    check(vke::rayTracingTextureCapacity(limits, 576) == 2000 - 576 - vke::s_rayTracingSamplerReserve,
          "what the layout holds besides counts against a set's limits");
    limits = limitsOf(2000);
    limits.perSetSamplers = 1048576;
    limits.perSetSampledImages = 1048576;
    check(vke::rayTracingTextureCapacity(limits, 576) == 2000 - vke::s_rayTracingSamplerReserve,
          "but not against a stage's");
    check(vke::rayTracingTextureCapacity(limitsOf(100), 576) == 1, "and leaves at least one slot");
  }

  void checkSlotsInOrder()
  {
    vke::TextureSlots slots;
    slots.reserve(8);

    const auto a = slots.assign(texture(0));
    const auto b = slots.assign(texture(1));
    const auto again = slots.assign(texture(0));

    check(a.slot == 0 && a.added && !a.overflowed, "the first texture takes slot 0");
    check(b.slot == 1 && b.added, "the next texture takes slot 1");
    check(again.slot == 0 && !again.added, "a texture seen again keeps its slot");
    check(slots.size() == 2, "only distinct textures take slots");
    check(slots.overflowCount() == 0, "no overflow below the capacity");
  }

  void checkOverflow()
  {
    vke::TextureSlots slots;
    slots.reserve(4);

    bool inRange = true;
    for (size_t i = 0; i < 6; ++i)
    {
      const auto assignment = slots.assign(texture(i));
      inRange = inRange && assignment.slot < slots.capacity();
      check(assignment.overflowed == (i >= 4), "only textures past the capacity overflow");
      check(assignment.added == (i < 4), "only textures within the capacity are added");
    }

    check(inRange, "a slot never reaches the capacity");
    check(slots.size() == 4, "the slots stop at the capacity");
    check(slots.overflowCount() == 2, "each overflowing lookup is counted");
    check(slots.assign(texture(5)).slot == 0, "an overflowed texture falls back to slot 0");
    check(slots.assign(texture(3)).slot == 3, "a texture within the capacity keeps its slot after an overflow");
  }

  void checkClear()
  {
    vke::TextureSlots slots;
    slots.reserve(4);

    for (size_t i = 0; i < 6; ++i)
    {
      (void)slots.assign(texture(i));
    }

    slots.clear();
    check(slots.size() == 0 && slots.overflowCount() == 0, "clear drops the slots and the overflow count");

    const auto first = slots.assign(texture(5));
    check(first.slot == 0 && first.added, "a cleared table forgets earlier textures");
    check(slots.assign(texture(2)).slot == 1, "slots restart in the new order");
  }

  void checkLargeScene()
  {
    // More textures than the old fixed 256, each seen twice, as objects with their own texture and specular map are
    vke::TextureSlots slots;
    slots.reserve(vke::s_rayTracingTextureCeiling);

    bool dense = true;
    for (size_t i = 0; i < 600; ++i)
    {
      dense = dense && slots.assign(texture(i)).slot == i;
    }
    for (size_t i = 0; i < 600; ++i)
    {
      dense = dense && slots.assign(texture(i)).slot == i;
    }

    check(dense, "hundreds of distinct textures each get their own slot");
    check(slots.size() == 600 && slots.overflowCount() == 0, "600 textures fit without overflow");

    slots.clear();
    for (size_t i = 0; i < g_textures.size(); ++i)
    {
      (void)slots.assign(texture(i));
    }

    check(slots.size() == vke::s_rayTracingTextureCeiling, "a full table holds exactly the capacity");
    check(slots.overflowCount() == g_textures.size() - vke::s_rayTracingTextureCeiling, "the rest overflow");
  }

  void checkNullKey()
  {
    vke::TextureSlots slots;
    slots.reserve(2);

    check(slots.assign(nullptr).slot == 0 && slots.assign(nullptr).slot == 0 && slots.size() == 1,
          "a null key is an ordinary key");
  }

  // A truncated table must answer as one that was only ever given the keys it kept
  void checkTruncate()
  {
    constexpr uint32_t capacity = 64;
    constexpr size_t keys = 200;

    int mismatches = 0;

    for (size_t kept = 0; kept <= capacity; ++kept)
    {
      vke::TextureSlots truncated;
      vke::TextureSlots rebuilt;
      truncated.reserve(capacity);
      rebuilt.reserve(capacity);

      // Fuller than it holds, so that probe chains collide and some lookups overflow
      for (size_t i = 0; i < capacity + 5; ++i)
      {
        static_cast<void>(truncated.assign(texture(i * 37 % keys)));
      }

      truncated.truncate(static_cast<uint32_t>(kept));

      for (size_t i = 0; i < kept; ++i)
      {
        static_cast<void>(rebuilt.assign(texture(i * 37 % keys)));
      }

      mismatches += truncated.size() == rebuilt.size() ? 0 : 1;
      mismatches += kept < capacity && truncated.overflowCount() != 0 ? 1 : 0;

      // The kept keys first, then new ones in an order of their own
      for (size_t i = 0; i < kept + keys; ++i)
      {
        const void* key = texture(i < kept ? i * 37 % keys : (i - kept) * 91 % keys);
        const auto a = truncated.assign(key);
        const auto b = rebuilt.assign(key);

        mismatches += a.slot == b.slot && a.added == b.added && a.overflowed == b.overflowed ? 0 : 1;
      }
    }

    check(mismatches == 0, "a truncated table answers as one rebuilt from the keys it kept");
  }

} // namespace

int main()
{
  checkCapacity();
  checkSlotsInOrder();
  checkTruncate();
  checkOverflow();
  checkClear();
  checkLargeScene();
  checkNullKey();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
