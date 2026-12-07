# Vulkan
find_package(Vulkan REQUIRED)

# Worker threads
find_package(Threads REQUIRED)

# Configure and fetch third-party libraries
include(cmake/External.cmake)

# Set up dependency lists
set(VULKAN_ENGINE_LINK_LIBRARIES
  Vulkan::Vulkan
  glfw
  assimp::assimp
  glm::glm-header-only
  imgui
  freetype
  Threads::Threads
)

set(VULKAN_ENGINE_INCLUDE_DIRECTORIES
  ${VKE_STB_INCLUDE_DIR}
)