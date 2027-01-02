project("modelResidency")

find_package(Threads REQUIRED)

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
set(ENGINE_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
set(ASSETS_SOURCES ${ENGINE_SOURCES}/components/assets)

add_executable(${PROJECT_NAME}
  main.cpp
  Check.h
  Layout.cpp
  Policy.cpp
  Source.cpp
  Streaming.cpp
  ${ASSETS_SOURCES}/cache/CacheDirectory.cpp
  ${ASSETS_SOURCES}/cache/CacheFile.cpp
  ${ASSETS_SOURCES}/cache/DerivedDataCache.cpp
  ${ASSETS_SOURCES}/cache/RegularFile.cpp
  ${ASSETS_SOURCES}/fonts/Utf8.cpp
  ${ASSETS_SOURCES}/objects/ModelFile.cpp
  ${ASSETS_SOURCES}/objects/ModelImport.cpp
  ${ASSETS_SOURCES}/objects/ModelIOSystem.cpp
  ${ASSETS_SOURCES}/objects/ModelLevels.cpp
  ${ASSETS_SOURCES}/objects/ModelLod.cpp
  ${ASSETS_SOURCES}/objects/ModelLodCache.cpp
  ${ASSETS_SOURCES}/objects/ModelReference.cpp
  ${ASSETS_SOURCES}/objects/ModelSource.cpp
  ${ASSETS_SOURCES}/objects/PackedModelCache.cpp
  ${ASSETS_SOURCES}/objects/RigClipReader.cpp
  ${ASSETS_SOURCES}/objects/RigDefects.cpp
  ${ASSETS_SOURCES}/objects/RiggedModelFile.cpp
  ${ASSETS_SOURCES}/objects/RigPose.cpp
  ${ASSETS_SOURCES}/objects/RigShapeReader.cpp
  ${ASSETS_SOURCES}/objects/RigShapes.cpp
  ${ASSETS_SOURCES}/objects/RigSkin.cpp
  ${ASSETS_SOURCES}/objects/RigSkinReader.cpp
  ${ASSETS_SOURCES}/objects/VertexSnap.cpp
  ${ASSETS_SOURCES}/residency/ResidencyPlanner.cpp
  ${ENGINE_SOURCES}/utilities/JobPool.cpp
)

# Vulkan headers only (Vertex.h): the check never calls into the loader. Imported targets are directory-scoped.
find_package(Vulkan REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE
  Threads::Threads
  Vulkan::Headers
  assimp::assimp
  glm::glm-header-only
  meshoptimizer::meshoptimizer
)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VULKAN_HPP_NO_STRUCT_CONSTRUCTORS
  VULKAN_HPP_DISPATCH_LOADER_DYNAMIC
)

# The engine sources compiled here include each other by paths rooted at source/, which the engine target exports
target_include_directories(${PROJECT_NAME} PRIVATE ${ENGINE_SOURCES})
