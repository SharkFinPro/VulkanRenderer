project("modelImport")

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
add_executable(${PROJECT_NAME}
  main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/fonts/Utf8.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/ModelFile.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/ModelImport.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/ModelIOSystem.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/ModelReference.cpp
)

# Vulkan headers only (Vertex.h): the check never calls into the loader. Imported targets are directory-scoped.
find_package(Vulkan REQUIRED)
find_package(Threads REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE Vulkan::Headers assimp::assimp glm::glm-header-only Threads::Threads)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VULKAN_HPP_NO_STRUCT_CONSTRUCTORS
  VULKAN_HPP_DISPATCH_LOADER_DYNAMIC
)

# The engine sources compiled here include each other by paths rooted at source/, which the engine target exports
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
