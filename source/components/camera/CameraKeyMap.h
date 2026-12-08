#ifndef VKE_CAMERA_KEY_MAP_H
#define VKE_CAMERA_KEY_MAP_H

namespace vke {

  inline constexpr int CAMERA_KEY_UNBOUND = -1; // GLFW_KEY_UNKNOWN

  // GLFW_MOD_SHIFT, GLFW_MOD_CONTROL, GLFW_MOD_ALT and GLFW_MOD_SUPER
  inline constexpr int CAMERA_MOD_SHIFT = 0x1;
  inline constexpr int CAMERA_MOD_CONTROL = 0x2;
  inline constexpr int CAMERA_MOD_ALT = 0x4;
  inline constexpr int CAMERA_MOD_SUPER = 0x8;

  namespace detail {

    // GLFW_KEY_LEFT_SHIFT .. GLFW_KEY_RIGHT_SUPER
    inline constexpr int CAMERA_KEY_LEFT_SHIFT = 340;
    inline constexpr int CAMERA_KEY_LEFT_CONTROL = 341;
    inline constexpr int CAMERA_KEY_LEFT_ALT = 342;
    inline constexpr int CAMERA_KEY_LEFT_SUPER = 343;
    inline constexpr int CAMERA_KEY_RIGHT_SHIFT = 344;
    inline constexpr int CAMERA_KEY_RIGHT_CONTROL = 345;
    inline constexpr int CAMERA_KEY_RIGHT_ALT = 346;
    inline constexpr int CAMERA_KEY_RIGHT_SUPER = 347;

  } // namespace detail

  // A GLFW key code plus modifiers that must also be held (either the left or right key of each). Other bits are
  // ignored. With no modifiers the binding fires whether or not modifiers are held. A negative key never fires.
  struct CameraKeyBinding {
    int key = CAMERA_KEY_UNBOUND;
    int modifiers = 0;
  };

  struct CameraKeyMap {
    CameraKeyBinding forward{ .key = 87 };  // GLFW_KEY_W
    CameraKeyBinding back{ .key = 83 };     // GLFW_KEY_S
    CameraKeyBinding left{ .key = 65 };     // GLFW_KEY_A
    CameraKeyBinding right{ .key = 68 };    // GLFW_KEY_D
    CameraKeyBinding up{ .key = 32 };       // GLFW_KEY_SPACE
    CameraKeyBinding down{ .key = 340 };    // GLFW_KEY_LEFT_SHIFT
  };

  // Each axis is -1, 0 or 1: forward minus back, right minus left, up minus down.
  struct CameraMovementInput {
    int forward = 0;
    int right = 0;
    int up = 0;
  };

  template <typename IsPressed>
  [[nodiscard]] bool isCameraBindingHeld(const CameraKeyBinding& binding, IsPressed&& isPressed)
  {
    if (binding.key < 0 || !isPressed(binding.key))
    {
      return false;
    }

    const auto modifierHeld = [&binding, &isPressed](const int mask, const int leftKey, const int rightKey) {
      return (binding.modifiers & mask) == 0 || isPressed(leftKey) || isPressed(rightKey);
    };

    return modifierHeld(CAMERA_MOD_SHIFT, detail::CAMERA_KEY_LEFT_SHIFT, detail::CAMERA_KEY_RIGHT_SHIFT)
      && modifierHeld(CAMERA_MOD_CONTROL, detail::CAMERA_KEY_LEFT_CONTROL, detail::CAMERA_KEY_RIGHT_CONTROL)
      && modifierHeld(CAMERA_MOD_ALT, detail::CAMERA_KEY_LEFT_ALT, detail::CAMERA_KEY_RIGHT_ALT)
      && modifierHeld(CAMERA_MOD_SUPER, detail::CAMERA_KEY_LEFT_SUPER, detail::CAMERA_KEY_RIGHT_SUPER);
  }

  template <typename IsPressed>
  [[nodiscard]] CameraMovementInput readCameraMovement(const CameraKeyMap& keyMap, IsPressed&& isPressed)
  {
    const auto axis = [&isPressed](const CameraKeyBinding& positive, const CameraKeyBinding& negative) {
      return (isCameraBindingHeld(positive, isPressed) ? 1 : 0) - (isCameraBindingHeld(negative, isPressed) ? 1 : 0);
    };

    return {
      .forward = axis(keyMap.forward, keyMap.back),
      .right = axis(keyMap.right, keyMap.left),
      .up = axis(keyMap.up, keyMap.down)
    };
  }

} // namespace vke

#endif //VKE_CAMERA_KEY_MAP_H
