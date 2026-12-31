#ifndef VKE_TEST_APPLICATIONINPUT_H
#define VKE_TEST_APPLICATIONINPUT_H

#include "../common/testConfig.h"
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/camera/Camera.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/components/renderingManager/renderer3D/MousePicker.h>
#include <source/components/renderingManager/renderer3D/Renderer3D.h>
#include <source/VulkanEngine.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// Two on request views in one panel, under a mouse the script plays into ImGui itself (the desktop's is not touched):
// which of them is hovered, focused and dragged, the panel's layout, and a one-shot pick through an idle view.
class ApplicationInput {
public:
  ApplicationInput(vke::VulkanEngine& renderer,
                   std::shared_ptr<vke::View> mainView,
                   std::shared_ptr<vke::RenderObject> object)
    : m_renderer(renderer), m_mainView(std::move(mainView)), m_object(std::move(object))
  {
    m_mainView->setRendering(vke::ViewRendering::onRequest);
    m_first = createView("First");
    m_second = createView("Second");

    // Runs after the platform backend has queued the real mouse, and before ImGui reads the queue
    ImGuiContextHook hook;
    hook.Type = ImGuiContextHookType_NewFramePre;
    hook.UserData = this;
    hook.Callback = [](ImGuiContext*, ImGuiContextHook* self) {
      static_cast<ApplicationInput*>(self->UserData)->playMouse();
    };
    m_hook = ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);

    createSteps();
  }

  ~ApplicationInput()
  {
    ImGui::RemoveContextHook(ImGui::GetCurrentContext(), m_hook);
  }

  ApplicationInput(const ApplicationInput&) = delete;
  ApplicationInput& operator=(const ApplicationInput&) = delete;

  // Builds the panel. Returns false once every step has passed.
  bool update()
  {
    const bool running = runScript();

    if (running)
    {
      displayPanel();
    }

    return running;
  }

private:
  enum class Target {
    blank,
    first,
    second,
    button
  };

  // Which view the step expects to be hovered, focused and right dragged: 0 none, 1 the first, 2 the second
  struct Step {
    std::string name;
    std::function<void()> action;
    int hovered = 0;
    int focused = 0;
    int dragged = 0;
  };

  static constexpr int settleFrames = 30;
  static constexpr int stepFrames = 10;

  vke::VulkanEngine& m_renderer;
  std::shared_ptr<vke::View> m_mainView;
  std::shared_ptr<vke::RenderObject> m_object;
  std::shared_ptr<vke::View> m_first;
  std::shared_ptr<vke::View> m_second;

  ImGuiID m_hook = 0;
  Target m_target = Target::blank;
  bool m_left = false;
  bool m_right = false;
  bool m_wheel = false;
  bool m_typing = false;

  ImVec2 m_blank;
  ImVec2 m_button;
  char m_text[16] {};

  int m_picks = 0;
  bool m_pickedObject = false;
  uint64_t m_rendersBeforePick = 0;

  std::vector<Step> m_steps;
  size_t m_step = 0;
  int m_frame = 0;

  static void require(const bool condition,
                      const std::string& what)
  {
    if (!condition)
    {
      throw std::runtime_error("application input: " + what);
    }
  }

  [[nodiscard]] std::shared_ptr<vke::View> createView(const std::string& name) const
  {
    const auto view = m_renderer.getRenderingManager()->createView(testView({
      .name = name,
      .presentation = vke::ViewPresentation::application,
      .rendering = vke::ViewRendering::onRequest
    }));

    // Looking at the cube at the origin, which the middle of the image then shows
    const vke::Camera camera(vke::EngineConfig::Camera{ .position = { 0.0f, 0.0f, -6.0f } });
    view->setCameraParameters(camera.getPosition(), camera.getViewMatrix());

    return view;
  }

  [[nodiscard]] static ImVec2 center(const vke::View& view)
  {
    const vke::ViewRect rect = view.getRect();

    return { rect.x + rect.width / 2.0f, rect.y + rect.height / 2.0f };
  }

  [[nodiscard]] ImVec2 targetPosition() const
  {
    switch (m_target)
    {
      case Target::first:
        return center(*m_first);
      case Target::second:
        return center(*m_second);
      case Target::button:
        return m_button;
      case Target::blank:
        break;
    }

    return m_blank;
  }

  void playMouse() const
  {
    ImGui::GetCurrentContext()->InputEventsQueue.clear();

    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 position = targetPosition();

    io.AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
    io.AddMousePosEvent(position.x, position.y);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, m_left);
    io.AddMouseButtonEvent(ImGuiMouseButton_Right, m_right);

    if (m_wheel)
    {
      io.AddMouseWheelEvent(0.0f, 1.0f);
    }
  }

  void displayPanel()
  {
    if (m_frame <= 3)
    {
      const ImVec2 main = ImGui::GetMainViewport()->Pos;
      ImGui::SetNextWindowPos({ main.x + 420.0f, main.y + 60.0f });
      ImGui::SetNextWindowFocus();
    }

    ImGui::SetNextWindowSize({ 520.0f, 400.0f });

    if (ImGui::Begin("Input", nullptr, ImGuiWindowFlags_NoSavedSettings))
    {
      if (m_typing)
      {
        m_typing = false;
        ImGui::SetKeyboardFocusHere();
      }

      ImGui::InputText("##text", m_text, sizeof(m_text));
      displayViews();

      ImGui::Button("Elsewhere", { 200.0f, 40.0f });
      m_button = { ImGui::GetItemRectMin().x + 100.0f, ImGui::GetItemRectMin().y + 20.0f };
      m_blank = { m_button.x, m_button.y + 50.0f };
    }

    ImGui::End();
  }

  void displayViews() const
  {
    const float top = ImGui::GetCursorScreenPos().y;

    m_first->drawImage(230.0f, 150.0f);
    ImGui::SameLine();
    m_second->drawImage(230.0f, 100.0f);

    // As after two images, the taller one first
    const float below = top + 150.0f + ImGui::GetStyle().ItemSpacing.y;
    require(std::abs(ImGui::GetCursorScreenPos().y - below) < 0.5f, "a view after SameLine shrank its line");
  }

  bool runScript()
  {
    const int frame = m_frame++;

    if (frame < settleFrames || (frame - settleFrames) % stepFrames != 0)
    {
      return true;
    }

    if (frame != settleFrames)
    {
      checkStep(m_steps[m_step++]);
    }

    if (m_step == m_steps.size())
    {
      std::cout << "Application input: " << m_steps.size() << " steps passed" << std::endl;
      return false;
    }

    m_steps[m_step].action();

    return true;
  }

  void checkStep(const Step& step) const
  {
    const auto which = [](const bool first, const bool second) {
      return (first ? 1 : 0) + (second ? 2 : 0);
    };

    const auto expect = [&step](const int actual, const int expected, const std::string& what) {
      require(actual == expected, step.name + ": " + what + " " + std::to_string(actual) + ", not " +
                                    std::to_string(expected));
    };

    expect(which(m_first->isHovered(), m_second->isHovered()), step.hovered, "hovered");
    expect(which(m_first->isFocused(), m_second->isFocused()), step.focused, "focused");
    expect(which(m_first->isRightDragged(), m_second->isRightDragged()), step.dragged, "dragged");
  }

  void createSteps()
  {
    addMouseSteps();
    addFocusSteps();
    addPickSteps();
  }

  void addMouseSteps()
  {
    m_steps = {
      { "over the panel", [] {} },
      { "over the first", [this] { m_target = Target::first; }, 1 },
      { "left press on it", [this] { m_left = true; }, 1, 1 },
      { "left release", [this] { m_left = false; }, 1, 1 },
      { "wheel over the second", [this] { m_target = Target::second; m_wheel = true; }, 2, 1 },
      { "right press on it", [this] { m_wheel = false; m_right = true; }, 2, 2, 2 },
      { "right drag off it", [this] { m_target = Target::blank; }, 0, 2, 2 },
      { "right release", [this] { m_right = false; }, 0, 2 }
    };
  }

  void addFocusSteps()
  {
    const std::vector<Step> steps {
      { "over the panel's button", [this] { m_target = Target::button; }, 0, 2 },
      { "press on it", [this] { m_left = true; } },
      { "release", [this] { m_left = false; } },
      { "back over the first", [this] { m_target = Target::first; }, 1 },
      { "press on it again", [this] { m_left = true; }, 1, 1 },
      { "release it", [this] { m_left = false; }, 1, 1 },
      { "typing", [this] { m_typing = true; }, 1 }
    };

    m_steps.insert(m_steps.end(), steps.begin(), steps.end());
  }

  void addPickSteps()
  {
    const std::vector<Step> steps {
      { "over the idle second", [this] { m_target = Target::second; }, 2 },
      { "pick through it", [this] { requestPick(); }, 2 },
      { "picked", [this] { checkPick(); }, 2 }
    };

    m_steps.insert(m_steps.end(), steps.begin(), steps.end());
  }

  void requestPick()
  {
    m_rendersBeforePick = m_second->getRenderedFrameCount();

    m_renderer.getRenderingManager()->getRenderer3D()->getMousePicker()->requestPick(
      [this](const std::optional<vke::PickResult>& result) {
        ++m_picks;
        m_pickedObject = result && result->renderObject == m_object;
      });

    m_second->requestRender(1);
  }

  void checkPick() const
  {
    require(m_picks == 1, "the pick was not answered");
    require(m_pickedObject, "the pick did not find the object under the cursor");

    // The requested frame, and the one that took the pick
    require(m_second->getRenderedFrameCount() == m_rendersBeforePick + 2, "the picked view rendered the wrong frames");
  }
};

#endif //VKE_TEST_APPLICATIONINPUT_H
