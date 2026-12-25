#ifndef VKE_IMGUIINSTANCE_H
#define VKE_IMGUIINSTANCE_H

#include "EngineConfig.h"
#include "utilities/EventSystem.h"
#include <imgui.h>
#include <vulkan/vulkan_raii.hpp>
#include <memory>
#include <unordered_map>

struct ImGuiDockNode;

namespace vke {

  class CommandBuffer;
  struct ContentScaleEvent;
  class Window;
  class Instance;
  class LogicalDevice;

  // A null pointer argument to a dock call or to setDockedWindowMinimumSize() throws std::invalid_argument.
  class ImGuiInstance {
  public:
    ImGuiInstance(const std::shared_ptr<Window>& window,
                  const std::shared_ptr<Instance>& instance,
                  const std::shared_ptr<LogicalDevice>& logicalDevice,
                  vk::Format swapchainImageFormat,
                  const EngineConfig::ImGui& config);

    ~ImGuiInstance();

    // Shuts the ImGui backends down, destroys the context and the descriptor pool, and leaves the instance inert:
    // createNewFrame() and the dock functions then throw std::logic_error. Idempotent, and run by the destructor. The
    // device must be idle and still exist; textures remove their ImGui descriptor sets first, so shut it down after
    // them. The engine calls it at that point of its destructor.
    void shutdown();

    void createNewFrame();

    void dockTop(const char* widget) const;

    void dockBottom(const char* widget) const;

    void dockLeft(const char* widget) const;

    void dockRight(const char* widget) const;

    void dockCenter(const char* widget) const;

    void setTopDockPercent(float percent);

    void setBottomDockPercent(float percent);

    void setLeftDockPercent(float percent);

    void setRightDockPercent(float percent);

    // Docking discards ImGui size constraints, so this floor is enforced on the node holding the window inside the
    // engine's dockspace, and every tab's floor in that node applies. The widget is matched by ImGui ID like dockTop(),
    // so "Label##id" must be passed in full. Size is in unscaled pixels; a zero size removes the floor.
    void setDockedWindowMinimumSize(const char* widget,
                                    ImVec2 minimumSize);

    static ImGuiContext* getImGuiContext();

    void setMenuBarHeight(float height);

    // extent is the size of the image drawn into, in pixels.
    static void render(const std::shared_ptr<CommandBuffer>& commandBuffer,
                       vk::Extent2D extent);

    // Ends the frame and draws only the detached windows, for frames where the main window can't be drawn to.
    static void renderDetachedWindows();

    // Whether a window detached from the main window is on screen (not minimized).
    [[nodiscard]] static bool hasVisibleDetachedWindows();

  private:
    std::shared_ptr<Window> m_window;

    vk::raii::DescriptorPool m_descriptorPool = nullptr;

    bool m_shutDown = false;

    ImGuiStyle m_baseStyle;

    // The default layout is built when no dock tree exists yet or a dock percent changes, so a layout the application
    // loaded before the first frame (imgui.ini or LoadIniSettingsFromMemory) survives that frame.
    bool m_dockNeedsUpdate = false;

    bool m_useDockSpace;

    // Must match the color attachment format of the swapchain pass ImGui renders into.
    // Stored as a member because the ImGui Vulkan backend reads it again when it creates the first detached window.
    VkFormat m_swapchainColorFormat = VK_FORMAT_UNDEFINED;

    float m_topDockPercent = 0.15f;
    float m_bottomDockPercent = 0.2f;
    float m_leftDockPercent = 0.3f;
    float m_rightDockPercent = 0.3f;

    ImGuiID m_mainDock = 0;
    ImGuiID m_topDock = 0;
    ImGuiID m_bottomDock = 0;
    ImGuiID m_leftDock = 0;
    ImGuiID m_rightDock = 0;
    ImGuiID m_centerDock = 0;

    float m_menuBarHeight = 0.0f;

    std::unordered_map<ImGuiID, ImVec2> m_dockedWindowMinimumSizes;

    EventListener<ContentScaleEvent> m_contentScaleEventListener;

    // A content scale change waiting for the start of the next frame
    bool m_contentScalePending = false;

    void createDescriptorPool(const std::shared_ptr<LogicalDevice>& logicalDevice,
                              uint32_t maxImGuiTextures);

    // Throws std::logic_error after shutdown()
    void requireActive(const char* operation) const;

    void markDockNeedsUpdate();

    void initFromWindow();

    void applyContentScale();

    void displayDockSpace();

    void applyResizeCursor() const;

    void enforceDockedWindowMinimumSizes(ImGuiID dockSpaceID) const;

    void enforceDockNodeMinimumSize(ImGuiDockNode* node) const;

    static void layoutDockNodeSubtree(ImGuiDockNode* node,
                                      ImVec2 pos,
                                      ImVec2 size);

    [[nodiscard]] ImVec2 getDockNodeMinimumSize(const ImGuiDockNode* node) const;

    static float getViewportDpiScale(ImGuiViewport* viewport);

    // ImGui's own GLFW backend creates a plain GLFW window per detached viewport and installs only its own key/
    // scroll callbacks on it (unlike the main window's, which chains through ImGui_ImplGlfw_InstallCallbacks), so
    // without this a detached window's input never reaches vke::Window. Wraps Platform_CreateWindow/DestroyWindow
    // to also forward key/scroll events there.
    static void enableSecondaryWindowInput(const std::shared_ptr<Window>& window);

    static void forwardPlatformCreateWindow(ImGuiViewport* viewport);

    static void forwardPlatformDestroyWindow(ImGuiViewport* viewport);

    // Only one vke::Window exists per process, so a static pointer is enough for the platform trampolines above
    // (which ImGui calls with no per-viewport user data of ours) to reach it.
    static Window* s_inputWindow;
    static void (*s_platformCreateWindow)(ImGuiViewport*);
    static void (*s_platformDestroyWindow)(ImGuiViewport*);
    static bool (*s_platformGetWindowMinimized)(ImGuiViewport*);

    static bool getViewportMinimized(ImGuiViewport* viewport);

    static void renderPlatformWindows();

    static void renderDrawData(const std::shared_ptr<CommandBuffer>& commandBuffer);
  };

} // namespace vke

#endif //VKE_IMGUIINSTANCE_H
