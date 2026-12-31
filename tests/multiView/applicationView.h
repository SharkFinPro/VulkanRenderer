#ifndef VKE_TEST_APPLICATIONVIEW_H
#define VKE_TEST_APPLICATIONVIEW_H

#include "../common/testConfig.h"
#include <source/components/assets/objects/RenderObject.h>
#include <source/components/camera/Camera.h>
#include <source/components/renderingManager/RenderingManager.h>
#include <source/components/renderingManager/View.h>
#include <source/utilities/TransformHistory.h>
#include <source/VulkanEngine.h>
#include <glm/vec3.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// --application-view: an on request view the application places in a panel of its own, with a button that renders it.
// With --script it checks, step by step, how many frames render it, and the application's script closes the window.
class ApplicationView {
public:
  // object is one the application submits every frame
  ApplicationView(vke::VulkanEngine& renderer,
                  std::shared_ptr<vke::View> mainView,
                  std::shared_ptr<vke::RenderObject> object,
                  const bool script)
    : m_renderer(renderer), m_mainView(std::move(mainView)), m_object(std::move(object)), m_script(script)
  {
    const auto rendering = renderer.getRenderingManager();

    // Off until the script asks for it, so the steps that change the sample count are the ones that do
    rendering->setMultisampling(vke::Multisampling::off);
    createView();

    if (script)
    {
      createSteps();
    }
  }

  // Builds the panel. Returns false once the script has run every step.
  bool update()
  {
    if (m_script)
    {
      checkShownImage();
    }

    const bool running = !m_script || runScript();

    if (running)
    {
      displayPanel();
    }

    return running;
  }

  // Removes the view and leaves the scene as it was
  void finish()
  {
    m_renderer.getRenderingManager()->destroyView(m_view);
    m_object->setPosition({ 0.0f, 0.0f, 0.0f });
  }

private:
  struct Step {
    std::string name;
    std::function<void()> action;
    // Frames the application view, and the main view, render in the step
    uint64_t renders = 0;
    uint64_t mainRenders = stepFrames;
    std::function<void()> check = [] {};
  };

  static constexpr int settleFrames = 30;
  static constexpr uint64_t stepFrames = 10;
  static constexpr float imageHeight = 240.0f;

  vke::VulkanEngine& m_renderer;
  std::shared_ptr<vke::View> m_mainView;
  std::shared_ptr<vke::View> m_view;
  std::shared_ptr<vke::RenderObject> m_object;
  bool m_script;

  int m_panelFrames = 0;
  float m_panelWidth = 420.0f;
  float m_imageWidth = 0.0f;
  uint64_t m_shownImage = 0;
  uint64_t m_shownImageRenders = 0;
  bool m_collapsed = false;
  bool m_placed = true;
  bool m_replaceAfterDraw = false;
  bool m_checkMisuse = true;

  std::vector<Step> m_steps;
  size_t m_step = 0;
  int m_frame = 0;
  uint64_t m_renderedBefore = 0;
  uint64_t m_mainRenderedBefore = 0;

  static void require(const bool condition,
                      const std::string& what)
  {
    if (!condition)
    {
      throw std::runtime_error("application view: " + what);
    }
  }

  template <typename Call>
  static void requireLogicError(const Call& call,
                                const std::string& what)
  {
    try
    {
      call();
    }
    catch (const std::logic_error&)
    {
      return;
    }

    require(false, what + " did not throw std::logic_error");
  }

  template <typename Call>
  static void requireInvalidArgument(const Call& call,
                                     const std::string& what)
  {
    try
    {
      call();
    }
    catch (const std::invalid_argument&)
    {
      return;
    }

    require(false, what + " did not throw std::invalid_argument");
  }

  // The image the panel's last draw list sampled: its one texture that ImGui does not own, or 0 without one
  static uint64_t sampledImage()
  {
    const ImGuiWindow* window = ImGui::FindWindowByName("Panel");

    if (window == nullptr)
    {
      return 0;
    }

    for (const ImDrawCmd& command : window->DrawList->CmdBuffer)
    {
      if (command.TexRef._TexData == nullptr && command.ElemCount > 0)
      {
        return static_cast<uint64_t>(command.TexRef._TexID);
      }
    }

    return 0;
  }

  // Called before the panel is begun, while its draw list is the last frame's. A view that did not render must be shown
  // from the image it was shown from before.
  void checkShownImage()
  {
    const uint64_t image = sampledImage();
    const uint64_t renders = m_view->getRenderedFrameCount();

    require(image == 0 || m_shownImage == 0 || renders != m_shownImageRenders || image == m_shownImage,
            "a view that did not render changed the image it is shown from");

    m_shownImage = image;
    m_shownImageRenders = renders;
  }

  void createView()
  {
    const auto camera = std::make_shared<vke::Camera>(vke::EngineConfig::Camera{ .position = { 3.0f, -2.0f, -9.0f } });

    // Temporal history, exposure and bloom, so that frames after a gap exercise what carries over between frames
    m_view = m_renderer.getRenderingManager()->createView(testView({
      .name = "Application View",
      .presentation = vke::ViewPresentation::application,
      .rendering = vke::ViewRendering::onRequest,
      .camera = camera,
      .postProcess {
        .exposure { .mode = vke::ExposureMode::automatic },
        .bloom { .enabled = true },
        .taa { .enabled = true },
        .fog { .enabled = true }
      }
    }));
    m_view->setCameraParameters(camera->getPosition(), camera->getViewMatrix());

    m_view->setOverlay([this](ImDrawList*, const vke::ViewRect& rect) {
      ImGui::SetCursorScreenPos({ rect.x + 8.0f, rect.y + 8.0f });
      ImGui::SmallButton("Overlay");

      if (m_checkMisuse)
      {
        requireLogicError([this] { m_renderer.getRenderingManager()->destroyView(m_view); },
                          "destroyView from a placed view's overlay");
      }
    });
  }

  void displayPanel()
  {
    // Over the main window, whose position is known after the first frames; then the user may move it
    if (m_panelFrames < 3)
    {
      ++m_panelFrames;
      const ImVec2 main = ImGui::GetMainViewport()->Pos;
      ImGui::SetNextWindowPos({ main.x + 420.0f, main.y + 60.0f });
    }

    ImGui::SetNextWindowSize({ m_panelWidth, 360.0f });
    ImGui::SetNextWindowCollapsed(m_collapsed);

    if (ImGui::Begin("Panel", nullptr, ImGuiWindowFlags_NoSavedSettings))
    {
      ImGui::TextUnformatted("Above the view");

      if (m_placed)
      {
        displayView();
      }

      if (ImGui::Button("Render"))
      {
        m_view->requestRender();
      }

      ImGui::SameLine();
      ImGui::Text("Rendered %llu frames", static_cast<unsigned long long>(m_view->getRenderedFrameCount()));
    }

    ImGui::End();

    if (m_replaceAfterDraw)
    {
      // The destroyed view's image is in this frame's draw list
      m_replaceAfterDraw = false;
      m_renderer.getRenderingManager()->destroyView(m_view);
      requireLogicError([this] { m_view->drawImage(); }, "drawImage of a destroyed view");
      createView();
    }
  }

  void displayView()
  {
    m_view->drawImage(m_imageWidth, imageHeight);

    // The image's button, not the overlay's, is what the application can ask about
    require(ImGui::GetItemID() != 0 && ImGui::GetItemRectSize().y == imageHeight &&
              ImGui::GetItemRectMin().x == m_view->getRect().x && ImGui::GetItemRectMin().y == m_view->getRect().y,
            "the image's button is not the last item");

    if (m_checkMisuse)
    {
      m_checkMisuse = false;
      requireLogicError([this] { m_view->drawImage(); }, "a second drawImage in a frame");
      requireLogicError([this] { m_mainView->drawImage(); }, "drawImage of another presentation");
      requireInvalidArgument([this] { m_view->drawImage(std::numeric_limits<float>::infinity(), 0.0f); },
                             "drawImage of an infinite width");
      requireInvalidArgument([this] { m_view->drawImage(0.0f, std::numeric_limits<float>::quiet_NaN()); },
                             "drawImage of a height that is no number");
    }
  }

  // Each step acts in its first frame, and its renders are counted once its frames have been rendered
  bool runScript()
  {
    const int frame = m_frame++;

    if (frame < settleFrames || (frame - settleFrames) % stepFrames != 0)
    {
      return true;
    }

    if (frame == settleFrames)
    {
      require(m_view->getRenderedFrameCount() == 1, "it did not render exactly once when first shown");
    }
    else
    {
      checkStep(m_steps[m_step++]);
    }

    if (m_step == m_steps.size())
    {
      std::cout << "Application view: " << m_steps.size() << " steps passed" << std::endl;
      return false;
    }

    m_renderedBefore = m_view->getRenderedFrameCount();
    m_mainRenderedBefore = m_mainView->getRenderedFrameCount();
    m_steps[m_step].action();

    return true;
  }

  void checkStep(const Step& step) const
  {
    // A replaced view counts from 0
    const uint64_t rendered = m_view->getRenderedFrameCount();
    const uint64_t renders = rendered < m_renderedBefore ? rendered : rendered - m_renderedBefore;
    const uint64_t mainRenders = m_mainView->getRenderedFrameCount() - m_mainRenderedBefore;

    require(renders == step.renders, step.name + ": rendered " + std::to_string(renders) + " frames, not " +
                                       std::to_string(step.renders));
    require(mainRenders == step.mainRenders, step.name + ": the main view rendered " + std::to_string(mainRenders) +
                                               " frames, not " + std::to_string(step.mainRenders));
    require((m_view->getExtent().width != 0) == (m_placed && !m_collapsed), step.name + ": wrong extent");
    step.check();
  }

  void createSteps()
  {
    addVisibilitySteps();
    addChangeSteps();
    addGapSteps();
  }

  void addVisibilitySteps()
  {
    m_steps = {
      { "idle", [] {} },
      { "one request", [this] { m_view->requestRender(); }, 1 },
      { "three frames", [this] { m_view->requestRender(3); }, 3 },
      { "requests do not add up", [this] { m_view->requestRender(3); m_view->requestRender(1); }, 3 },
      { "collapsed", [this] { m_collapsed = true; } },
      { "requested while collapsed", [this] { m_view->requestRender(2); } },
      { "shown with a request", [this] { m_collapsed = false; }, 2 },
      { "collapsed again", [this] { m_collapsed = true; } },
      { "shown from its image", [this] { m_collapsed = false; } },
      { "resized", [this] { m_panelWidth = 520.0f; }, 1 },
      { "not placed", [this] { m_placed = false; } },
      { "placed again", [this] { m_placed = true; } }
    };
  }

  void addChangeSteps()
  {
    const auto rendering = m_renderer.getRenderingManager();
    const bool traced = rendering->isRayTracingEnabled();

    const std::vector<Step> steps {
      // Forward while everything is off keeps one sample
      { "forward shading", [this] { m_view->setShading(vke::ViewShading::forward); } },
      { "4x multisampling", [rendering] { rendering->setMultisampling(vke::Multisampling::x4); }, 1 },
      { "multisampling off", [rendering] { rendering->setMultisampling(vke::Multisampling::off); }, 1 },
      { "deferred shading", [this] { m_view->setShading(vke::ViewShading::deferred); } },
      { "ray tracing off", [rendering] { rendering->disableRayTracing(); } },
      { "raster request", [this] { m_view->requestRender(); }, 1 },
      { "ray tracing back", [rendering, traced] { if (traced) { rendering->enableRayTracing(); } } },
      { "request after it", [this] { m_view->requestRender(2); }, 2 },
      { "every frame", [this] { m_view->setRendering(vke::ViewRendering::everyFrame); }, stepFrames },
      // The request is made while it renders every frame, so it is ignored
      { "on request again",
        [this] {
          m_view->requestRender(3);
          m_view->setRendering(vke::ViewRendering::onRequest);
        } },
      { "wider than an image can be", [this] { m_imageWidth = 100000.0f; }, 1, stepFrames,
        [this] {
          require(m_view->getShownExtent().width >= 100000 && m_view->getExtent().width < 100000,
                  "the image was not limited");
        } },
      { "as wide as the panel", [this] { m_imageWidth = 0.0f; }, 1 },
      { "replaced after drawImage", [this] { m_replaceAfterDraw = true; }, 1 }
    };

    m_steps.insert(m_steps.end(), steps.begin(), steps.end());
  }

  void addGapSteps()
  {
    const std::vector<Step> steps {
      { "no view renders", [this] { m_mainView->setRendering(vke::ViewRendering::onRequest); }, 0, 0 },
      { "moved while no view renders", [this] { m_object->setPosition({ 0.0f, 0.5f, 0.0f }); }, 0, 0 },
      { "only the placed view", [this] { m_view->requestRender(); }, 1, 0,
        [this] {
          const vke::TransformHistory& history = m_object->getTransformHistory();
          require(history.previous == history.current, "an object moved across a gap in the frames shows motion");
        } },
      { "only the main view", [this] { m_mainView->requestRender(); }, 0, 1 },
      { "main view every frame", [this] { m_mainView->setRendering(vke::ViewRendering::everyFrame); } }
    };

    m_steps.insert(m_steps.end(), steps.begin(), steps.end());
  }
};

#endif //VKE_TEST_APPLICATIONVIEW_H
