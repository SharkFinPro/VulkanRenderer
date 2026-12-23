project("blendStates")

add_executable(${PROJECT_NAME} main.cpp)

# Headers only (GraphicsPipelineStates.h): the check never calls into the engine or the loader. Imported targets are
# directory-scoped.
find_package(Vulkan REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE Vulkan::Headers glm::glm-header-only)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VULKAN_HPP_NO_STRUCT_CONSTRUCTORS
  VULKAN_HPP_DISPATCH_LOADER_DYNAMIC
  VKE_PIPELINES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/pipelines"
)

target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
