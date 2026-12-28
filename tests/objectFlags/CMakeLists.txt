project("objectFlags")

add_executable(${PROJECT_NAME} main.cpp)

# Vulkan headers only (PipelineTypes.h): the check never calls into the loader. Imported targets are directory-scoped.
find_package(Vulkan REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE Vulkan::Headers glm::glm-header-only)

# Engine headers include each other by paths rooted at source/, which the engine target exports
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# The shaders whose constants the check reads
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders"
  VULKAN_HPP_NO_STRUCT_CONSTRUCTORS
)
