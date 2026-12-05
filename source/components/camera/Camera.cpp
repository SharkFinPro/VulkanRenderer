#include "Camera.h"
#include "components/window/Window.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>

namespace vke {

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
    handleZoom(window);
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

    if (window->keyIsPressed(GLFW_KEY_W))
    {
      m_position += m_speedSettings.cameraSpeed * m_direction * dt;
    }
    if (window->keyIsPressed(GLFW_KEY_S))
    {
      m_position -= m_speedSettings.cameraSpeed * m_direction * dt;
    }

    if (window->keyIsPressed(GLFW_KEY_A))
    {
      m_position -= m_speedSettings.cameraSpeed * pDirection * dt;
    }
    if (window->keyIsPressed(GLFW_KEY_D))
    {
      m_position += m_speedSettings.cameraSpeed * pDirection * dt;
    }

    if (window->keyIsPressed(GLFW_KEY_SPACE))
    {
      m_position += m_speedSettings.cameraSpeed * UP * dt;
    }
    if (window->keyIsPressed(GLFW_KEY_LEFT_SHIFT))
    {
      m_position -= m_speedSettings.cameraSpeed * UP * dt;
    }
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