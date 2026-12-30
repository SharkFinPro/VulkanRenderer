project("modelLod")

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
set(OBJECTS_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects)

add_executable(${PROJECT_NAME}
  main.cpp
  ${OBJECTS_SOURCES}/ModelLod.cpp
  ${OBJECTS_SOURCES}/VertexSnap.cpp
)

# Vulkan headers only (Vertex.h): the check never calls into the loader. Imported targets are directory-scoped.
find_package(Vulkan REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE Vulkan::Headers glm::glm-header-only meshoptimizer::meshoptimizer)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VULKAN_HPP_NO_STRUCT_CONSTRUCTORS
  VULKAN_HPP_DISPATCH_LOADER_DYNAMIC
)

# The engine sources compiled here include each other by paths rooted at source/, which the engine target exports
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
