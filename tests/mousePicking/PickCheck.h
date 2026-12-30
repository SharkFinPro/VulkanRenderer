#ifndef VKE_TESTS_PICKCHECK_H
#define VKE_TESTS_PICKCHECK_H

#include <source/components/assets/objects/RenderObject.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/MousePicker.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/VulkanEngine.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <vector>

// Picks at a grid of cursor positions over a view filling the main window, one at a time, by setting ImGui's cursor
// position, which no window system sees. The picked world position, projected back, is the center of the rendered pixel
// that was read, which must be the one under the cursor. Keep the real cursor off the window.
class PickCheck {
public:
  PickCheck(std::shared_ptr<vke::View> view,
            const std::vector<std::shared_ptr<vke::RenderObject>>& objects)
    : m_view(std::move(view)),
      m_objects(objects)
  {}

  [[nodiscard]] bool isFinished() const { return m_point == s_columns * s_rows || m_frames > s_maxFrames; }

  // Before each frame's render
  void step(const vke::VulkanEngine& renderer)
  {
    const vke::ViewRect rect = m_view->getRect();

    // The first frames have no view laid out, and models without levels yet
    if (++m_frames < s_warmupFrames || rect.width <= 0.0f)
    {
      return;
    }

    const ImVec2 cursor(rect.x + rect.width * (static_cast<float>(m_point % s_columns) + 0.5f) / s_columns,
                        rect.y + rect.height * (static_cast<float>(m_point / s_columns) + 0.5f) / s_rows);

    ImGui::GetIO().MousePos = cursor;

    if (!m_requested)
    {
      m_requested = true;

      renderer.getRenderingManager()->getRenderer3D()->getMousePicker()->requestPick(
        [this, cursor](const std::optional<vke::PickResult>& pick) {
          resolve(cursor, pick);
        });
    }
  }

  // Prints what was picked; false unless the grid ran, hit several objects and every hit was under the cursor
  [[nodiscard]] bool report() const
  {
    const vk::Extent2D rendered = m_view->getExtent();
    const vk::Extent2D shown = m_view->getShownExtent();
    const bool passed = m_point == s_columns * s_rows && m_hits >= s_minHits && m_hit.size() >= 3 && m_misplaced == 0;

    std::cout << "Pick check: rendered " << rendered.width << 'x' << rendered.height << ", shown " << shown.width << 'x'
              << shown.height << ", " << m_point << " points, " << m_hits << " hits on " << m_hit.size()
              << " objects, " << m_misplaced << " not under the cursor, worst " << m_worst << " rendered pixels\n"
              << (passed ? "Pick check passed" : "Pick check FAILED") << std::endl;

    return passed;
  }

private:
  static constexpr int s_columns = 24;
  static constexpr int s_rows = 18;
  static constexpr int s_warmupFrames = 30;
  static constexpr int s_maxFrames = 6000;
  static constexpr int s_minHits = 8;

  std::shared_ptr<vke::View> m_view;
  const std::vector<std::shared_ptr<vke::RenderObject>>& m_objects;
  std::set<const vke::RenderObject*> m_hit;
  int m_frames = 0;
  int m_point = 0;
  int m_hits = 0;
  int m_misplaced = 0;
  float m_worst = 0.0f;
  bool m_requested = false;

  void resolve(const ImVec2 cursor,
               const std::optional<vke::PickResult>& pick)
  {
    m_requested = false;
    ++m_point;

    if (!pick)
    {
      return;
    }

    ++m_hits;
    m_hit.insert(pick->renderObject.get());

    const vke::ViewRect rect = m_view->getRect();
    const vk::Extent2D rendered = m_view->getExtent();

    glm::mat4 projection = glm::perspective(
      glm::radians(m_view->getFieldOfView()),
      static_cast<float>(rendered.width) / static_cast<float>(rendered.height),
      m_view->getNearPlane(), m_view->getFarPlane());
    projection[1][1] *= -1.0f;

    const glm::vec4 clip = projection * m_view->getViewMatrix() * glm::vec4(pick->worldPosition, 1.0f);
    const float x = rect.x + (clip.x / clip.w * 0.5f + 0.5f) * rect.width;
    const float y = rect.y + (clip.y / clip.w * 0.5f + 0.5f) * rect.height;

    // In rendered pixels: the pixel's center is at most half of one away, plus rounding
    const float error = std::max(std::fabs(x - cursor.x) * static_cast<float>(rendered.width) / rect.width,
                                 std::fabs(y - cursor.y) * static_cast<float>(rendered.height) / rect.height);

    m_worst = std::max(m_worst, error);
    m_misplaced += error > 0.75f ? 1 : 0;

    const bool known = std::ranges::any_of(m_objects, [&pick](const auto& object) {
      return object == pick->renderObject;
    });
    m_misplaced += known ? 0 : 1;
  }
};

#endif //VKE_TESTS_PICKCHECK_H
