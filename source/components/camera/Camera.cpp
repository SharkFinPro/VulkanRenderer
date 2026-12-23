#include "Camera.h"
#include "components/window/Window.h"
#include "utilities/RequireArgument.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>

namespace vke {

  static_assert(CAMERA_KEY_UNBOUND == GLFW_KEY_UNKNOWN);
  static_assert(CameraKeyMap{}.forward.key == GLFW_KEY_W);
  static_assert(CameraKeyMap{}.back.key == GLFW_KEY_S);
  static_assert(CameraKeyMap{}.left.key == GLFW_KEY_A);
  static_assert(CameraKeyMap{}.right.key == GLFW_KEY_D);
  static_assert(CameraKeyMap{}.up.key == GLFW_KEY_SPACE);
  static_assert(CameraKeyMap{}.down.key == GLFW_KEY_LEFT_SHIFT);
  static_assert(CAMERA_MOD_SHIFT == GLFW_MOD_SHIFT);
  static_assert(CAMERA_MOD_CONTROL == GLFW_MOD_CONTROL);
  static_assert(CAMERA_MOD_ALT == GLFW_MOD_ALT);
  static_assert(CAMERA_MOD_SUPER == GLFW_MOD_SUPER);
  static_assert(detail::CAMERA_KEY_LEFT_SHIFT == GLFW_KEY_LEFT_SHIFT);
  static_assert(detail::CAMERA_KEY_LEFT_CONTROL == GLFW_KEY_LEFT_CONTROL);
  static_assert(detail::CAMERA_KEY_LEFT_ALT == GLFW_KEY_LEFT_ALT);
  static_assert(detail::CAMERA_KEY_LEFT_SUPER == GLFW_KEY_LEFT_SUPER);
  static_assert(detail::CAMERA_KEY_RIGHT_SHIFT == GLFW_KEY_RIGHT_SHIFT);
  static_assert(detail::CAMERA_KEY_RIGHT_CONTROL == GLFW_KEY_RIGHT_CONTROL);
  static_assert(detail::CAMERA_KEY_RIGHT_ALT == GLFW_KEY_RIGHT_ALT);
  static_assert(detail::CAMERA_KEY_RIGHT_SUPER == GLFW_KEY_RIGHT_SUPER);

  constexpr auto UP = glm::vec3(0.0f, 1.0f, 0.0f);

  Camera::Camera(const EngineConfig::Camera& config)
    : m_position(config.position), m_previousTime(std::chrono::steady_clock::now())
  {
    setSpeed(config.speed);

    // The view can be pushed before any rotation input, so the direction must already agree with the rotation.
    updateDirection();
  }

  glm::mat4 Camera::getViewMatrix() const
  {
    return lookAt(m_position, m_position + m_direction, UP);
  }

  glm::vec3 Camera::getPosition() const
  {
    return m_position;
  }

  void Camera::setSpeed(const float cameraSpeed)
  {
    m_speedSettings.speed = cameraSpeed * 50.0f;

    m_speedSettings.cameraSpeed = m_speedSettings.speed * 0.0005f;
    m_speedSettings.scrollSpeed = m_speedSettings.speed * 0.25f;
    m_speedSettings.swivelSpeed = m_speedSettings.speed * 0.005f;
  }

  void Camera::processInput(const std::shared_ptr<Window>& window, const bool move, const bool rotate)
  {
    requireArgument(window, "Camera::processInput", "window");

    const auto currentTime = std::chrono::steady_clock::now();
    const auto dt = std::chrono::duration<float>(currentTime - m_previousTime).count() * 1000.0f;
    m_previousTime = currentTime;

    handleRotation(window, rotate);

    if (move)
    {
      handleMovement(window, dt);
    }
  }

  void Camera::processScroll(const std::shared_ptr<Window>& window)
  {
    requireArgument(window, "Camera::processScroll", "window");

    handleZoom(window);
  }

  void Camera::setKeyMap(const CameraKeyMap& keyMap)
  {
    m_keyMap = keyMap;
  }

  const CameraKeyMap& Camera::getKeyMap() const
  {
    return m_keyMap;
  }

  void Camera::enable()
  {
    m_enabled = true;
  }

  void Camera::disable()
  {
    m_enabled = false;
  }

  bool Camera::isEnabled() const
  {
    return m_enabled;
  }

  void Camera::handleMovement(const std::shared_ptr<Window>& window, const float dt)
  {
    const auto pDirection = normalize(glm::vec3(
      -std::sin(glm::radians(m_rotation.yaw)),
      0.0f,
      std::cos(glm::radians(m_rotation.yaw))
    ));

    const auto input = readCameraMovement(m_keyMap, [&window](const int key) { return window->keyIsPressed(key); });

    const auto step = m_speedSettings.cameraSpeed * dt;
    m_position += static_cast<float>(input.forward) * step * m_direction;
    m_position += static_cast<float>(input.right) * step * pDirection;
    m_position += static_cast<float>(input.up) * step * UP;
  }

  void Camera::handleRotation(const std::shared_ptr<Window>& window, const bool rotate)
  {
    // The drag flag is only refreshed on frames that lay out the camera's views, so the button is checked too.
    if (rotate && window->buttonIsPressed(GLFW_MOUSE_BUTTON_RIGHT))
    {
      double mx, my, omx, omy;
      window->getCursorPos(mx, my);
      window->getPreviousCursorPos(omx, omy);

      const auto deltaMX = static_cast<float>(mx - omx) * m_speedSettings.swivelSpeed;
      const auto deltaMY = static_cast<float>(my - omy) * m_speedSettings.swivelSpeed;

      m_rotation.yaw += deltaMX;
      m_rotation.pitch -= deltaMY;

      m_rotation.pitch = std::clamp(m_rotation.pitch, -89.9f, 89.9f);
    }

    updateDirection();
  }

  void Camera::updateDirection()
  {
    m_direction = normalize(glm::vec3(
      std::cos(glm::radians(m_rotation.yaw)) * std::cos(glm::radians(m_rotation.pitch)),
      std::sin(glm::radians(m_rotation.pitch)),
      std::sin(glm::radians(m_rotation.yaw)) * std::cos(glm::radians(m_rotation.pitch))
    ));
  }

  void Camera::handleZoom(const std::shared_ptr<Window>& window)
  {
    m_position += static_cast<float>(window->getScroll()) * m_speedSettings.scrollSpeed * m_direction;
  }

} // namespace vke