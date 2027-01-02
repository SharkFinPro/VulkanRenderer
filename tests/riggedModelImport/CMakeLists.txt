project("riggedModelImport")

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
add_executable(${PROJECT_NAME}
  main.cpp
  FixtureChecks.cpp
  DefectChecks.cpp
  ClipChecks.cpp
  PoseChecks.cpp
  BlendChecks.cpp
  RestChecks.cpp
  ShapeChecks.cpp
  ShellChecks.cpp
  SkinChecks.cpp
  SkinShaderChecks.cpp
  SkinFileChecks.cpp
  SkinLevelChecks.cpp
  SmoothingChecks.cpp
  SmoothingShaderChecks.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/fonts/Utf8.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/ModelFile.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/ModelImport.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/ModelIOSystem.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/ModelLevels.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/ModelLod.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/ModelReference.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/RigDefects.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/RiggedModelFile.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/RigClipReader.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/RigPose.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/RigShapeReader.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/RigShapes.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/RigSkin.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/RigSkinReader.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/RigSmoothing.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/SkinLevels.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/VertexSnap.cpp
)

# Vulkan headers only (Vertex.h): the check never calls into the loader. Imported targets are directory-scoped.
find_package(Vulkan REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE Vulkan::Headers assimp::assimp glm::glm-header-only
  meshoptimizer::meshoptimizer)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VULKAN_HPP_NO_STRUCT_CONSTRUCTORS
  VULKAN_HPP_DISPATCH_LOADER_DYNAMIC
  VKE_TEST_MODELS="${CMAKE_CURRENT_SOURCE_DIR}/../assets/models"
)

# The engine sources compiled here include each other by paths rooted at source/, which the engine target exports
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
