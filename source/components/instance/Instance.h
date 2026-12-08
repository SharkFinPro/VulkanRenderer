#ifndef VKE_INSTANCE_H
#define VKE_INSTANCE_H

#include <GLFW/glfw3.h>
#include <vulkan/vulkan_raii.hpp>
#include <array>
#include <vector>

namespace vke {

  constexpr std::array<const char*, 1> validationLayers {
    "VK_LAYER_KHRONOS_validation"
  };

  class Instance {
  public:
    Instance();

    [[nodiscard]] vk::raii::SurfaceKHR createSurface(GLFWwindow* window) const;

    [[nodiscard]] std::vector<vk::raii::PhysicalDevice> getPhysicalDevices() const;

    static bool validationLayersEnabled();

    // Whether VK_EXT_debug_utils is enabled, for object names and command buffer labels in captures.
    [[nodiscard]] bool debugUtilsEnabled() const;

    friend class ImGuiInstance;

  private:
    vk::raii::Context m_context;

    vk::raii::Instance m_instance = nullptr;

    vk::raii::DebugUtilsMessengerEXT m_debugMessenger = nullptr;

    bool m_debugUtilsEnabled = false;

    void createDebugUtilsMessenger();

    [[nodiscard]] bool checkValidationLayerSupport() const;

    [[nodiscard]] std::vector<const char*> getRequiredExtensions() const;
  };

} // namespace vke

#endif //VKE_INSTANCE_H
