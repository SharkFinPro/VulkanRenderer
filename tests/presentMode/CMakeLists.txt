project("presentMode")

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
add_executable(${PROJECT_NAME}
  main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/window/PresentMode.cpp
)

target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# Vulkan headers only: the check never calls into the loader. Imported targets are directory-scoped, so find it here.
find_package(Vulkan REQUIRED)
# EngineConfig.h needs GLM. Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS)
target_link_libraries(${PROJECT_NAME} PRIVATE Vulkan::Headers glm::glm-header-only)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VULKAN_HPP_NO_STRUCT_CONSTRUCTORS
  VULKAN_HPP_DISPATCH_LOADER_DYNAMIC
)
