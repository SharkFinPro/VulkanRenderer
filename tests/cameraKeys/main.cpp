// Headless checks of the camera key map: which keys drive which movement axis. No engine, no GPU: ctest runs this.
#include "source/components/camera/CameraKeyMap.h"
#include <iostream>
#include <set>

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

  // A keyboard with a set of held keys. It records any query with a negative key, which must never happen.
  struct FakeKeyboard {
    std::set<int> held;
    bool everythingHeld = false;
    bool negativeQueried = false;

    bool operator()(const int key)
    {
      if (key < 0)
      {
        negativeQueried = true;
        return false;
      }

      return everythingHeld || held.contains(key);
    }
  };

  bool is(const vke::CameraMovementInput& input,
          const int forward,
          const int right,
          const int up)
  {
    return input.forward == forward && input.right == right && input.up == up;
  }

  vke::CameraMovementInput readMovement(const vke::CameraKeyMap& keyMap,
                                        FakeKeyboard& keyboard)
  {
    return vke::readCameraMovement(keyMap, [&keyboard](const int key) { return keyboard(key); });
  }

  void checkDefaults()
  {
    const vke::CameraKeyMap keyMap;

    FakeKeyboard none;
    check(is(readMovement(keyMap, none), 0, 0, 0), "nothing pressed moves nothing");
    check(!none.negativeQueried, "no negative key is queried with the defaults");

    const auto only = [&keyMap](const int key, const int forward, const int right, const int up) {
      FakeKeyboard keyboard{ .held = { key } };
      return is(readMovement(keyMap, keyboard), forward, right, up);
    };

    check(only(87, 1, 0, 0), "W moves forward");
    check(only(83, -1, 0, 0), "S moves back");
    check(only(65, 0, -1, 0), "A strafes left");
    check(only(68, 0, 1, 0), "D strafes right");
    check(only(32, 0, 0, 1), "Space moves up");
    check(only(340, 0, 0, -1), "Left Shift moves down");

    FakeKeyboard opposite{ .held = { 87, 83 } };
    check(is(readMovement(keyMap, opposite), 0, 0, 0), "opposite keys cancel");

    FakeKeyboard shiftW{ .held = { 340, 87 } };
    check(is(readMovement(keyMap, shiftW), 1, 0, -1), "an unmodified binding fires with modifiers held");
  }

  void checkRemap()
  {
    vke::CameraKeyMap keyMap;
    keyMap.forward.key = 265;

    FakeKeyboard w{ .held = { 87 } };
    check(is(readMovement(keyMap, w), 0, 0, 0), "the old forward key does nothing after a remap");

    FakeKeyboard arrow{ .held = { 265 } };
    check(is(readMovement(keyMap, arrow), 1, 0, 0), "the new forward key moves forward");

    FakeKeyboard back{ .held = { 83 } };
    check(is(readMovement(keyMap, back), -1, 0, 0), "an untouched binding keeps working");
  }

  void checkUnbound()
  {
    vke::CameraKeyMap keyMap;
    keyMap.forward.key = vke::CAMERA_KEY_UNBOUND;
    keyMap.back.key = vke::CAMERA_KEY_UNBOUND;
    keyMap.left.key = vke::CAMERA_KEY_UNBOUND;
    keyMap.right.key = vke::CAMERA_KEY_UNBOUND;
    keyMap.up.key = vke::CAMERA_KEY_UNBOUND;
    keyMap.down.key = vke::CAMERA_KEY_UNBOUND;

    FakeKeyboard keyboard{ .held = {}, .everythingHeld = true };
    check(is(readMovement(keyMap, keyboard), 0, 0, 0), "unbound actions never fire");
    check(!keyboard.negativeQueried, "an unbound action never queries a key");
  }

  void checkModifiers()
  {
    vke::CameraKeyMap keyMap;
    keyMap.up = { .key = 32, .modifiers = vke::CAMERA_MOD_CONTROL };

    FakeKeyboard space{ .held = { 32 } };
    check(is(readMovement(keyMap, space), 0, 0, 0), "a required modifier is needed");

    FakeKeyboard leftControl{ .held = { 32, 341 } };
    check(is(readMovement(keyMap, leftControl), 0, 0, 1), "the left modifier satisfies it");

    FakeKeyboard rightControl{ .held = { 32, 345 } };
    check(is(readMovement(keyMap, rightControl), 0, 0, 1), "the right modifier satisfies it");

    FakeKeyboard controlOnly{ .held = { 341 } };
    check(is(readMovement(keyMap, controlOnly), 0, 0, 0), "the modifier alone does not fire");

    keyMap = vke::CameraKeyMap{};
    keyMap.forward = { .key = 87, .modifiers = vke::CAMERA_MOD_CONTROL | vke::CAMERA_MOD_SHIFT };

    FakeKeyboard controlW{ .held = { 87, 345 } };
    check(is(readMovement(keyMap, controlW), 0, 0, 0), "control alone does not satisfy control and shift");

    FakeKeyboard shiftW{ .held = { 87, 344 } };
    check(is(readMovement(keyMap, shiftW), 0, 0, 0), "shift alone does not satisfy control and shift");

    FakeKeyboard both{ .held = { 87, 345, 340 } };
    check(readMovement(keyMap, both).forward == 1, "both modifiers satisfy control and shift");

    // Caps Lock and Num Lock bits (GLFW_MOD_CAPS_LOCK, GLFW_MOD_NUM_LOCK) are not modifiers the camera checks
    keyMap = vke::CameraKeyMap{};
    keyMap.forward.modifiers = 0x10 | 0x20;

    FakeKeyboard w{ .held = { 87 } };
    check(readMovement(keyMap, w).forward == 1, "other modifier bits are ignored");

    // A modifier key bound with its own modifier satisfies itself
    keyMap = vke::CameraKeyMap{};
    keyMap.down.modifiers = vke::CAMERA_MOD_SHIFT;

    FakeKeyboard leftShift{ .held = { 340 } };
    check(readMovement(keyMap, leftShift).up == -1, "a modifier key satisfies its own modifier");

    keyMap = vke::CameraKeyMap{};
    keyMap.up = { .key = vke::CAMERA_KEY_UNBOUND, .modifiers = vke::CAMERA_MOD_CONTROL };
    keyMap.down.key = vke::CAMERA_KEY_UNBOUND;

    FakeKeyboard everything{ .held = {}, .everythingHeld = true };
    check(readMovement(keyMap, everything).up == 0 && !everything.negativeQueried,
          "an unbound action with modifiers never fires or queries");
  }

  void checkSharedKey()
  {
    vke::CameraKeyMap keyMap;
    keyMap.forward.key = 87;
    keyMap.up.key = 87;

    FakeKeyboard keyboard{ .held = { 87 } };
    check(is(readMovement(keyMap, keyboard), 1, 0, 1), "one key bound to two actions fires both");
  }

} // namespace

int main()
{
  checkDefaults();
  checkRemap();
  checkUnbound();
  checkModifiers();
  checkSharedKey();

  std::cout << g_checks << " checks, " << g_failures << " failures\n";

  return g_failures == 0 ? 0 : 1;
}
