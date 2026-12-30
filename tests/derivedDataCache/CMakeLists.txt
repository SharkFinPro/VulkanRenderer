project("derivedDataCache")

find_package(Threads REQUIRED)

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
set(ASSETS_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets)

add_executable(${PROJECT_NAME}
  main.cpp
  Checks.h
  LodChecks.cpp
  MipChecks.cpp
  ${ASSETS_SOURCES}/cache/CacheDirectory.cpp
  ${ASSETS_SOURCES}/cache/CacheFile.cpp
  ${ASSETS_SOURCES}/cache/DerivedDataCache.cpp
  ${ASSETS_SOURCES}/cache/RegularFile.cpp
  ${ASSETS_SOURCES}/objects/ModelLod.cpp
  ${ASSETS_SOURCES}/objects/ModelLodCache.cpp
  ${ASSETS_SOURCES}/objects/VertexSnap.cpp
  ${ASSETS_SOURCES}/textures/BlockCompression.cpp
  ${ASSETS_SOURCES}/textures/ImageFile.cpp
  ${ASSETS_SOURCES}/textures/MipCache.cpp
  ${ASSETS_SOURCES}/textures/MipChain.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/utilities/JobPool.cpp
)

# Vulkan headers only (Vertex.h): the check never calls into the loader. Imported targets are directory-scoped.
find_package(Vulkan REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE
  Threads::Threads
  Vulkan::Headers
  glm::glm-header-only
  meshoptimizer::meshoptimizer
)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VULKAN_HPP_NO_STRUCT_CONSTRUCTORS
  VULKAN_HPP_DISPATCH_LOADER_DYNAMIC
)

# The engine sources compiled here include each other by paths rooted at source/, which the engine target exports
target_include_directories(${PROJECT_NAME} PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source
  ${VKE_STB_INCLUDE_DIR}
)
