project("keptShadowLists")

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
add_executable(${PROJECT_NAME}
  main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../objectSubmission/Allocations.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/renderingManager/renderer3D/DrawRun.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/utilities/Frustum.cpp
)
# Engine headers include each other by paths rooted at source/
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)

# The depth range Frustum.cpp asserts, as the engine sets it
target_compile_definitions(${PROJECT_NAME} PRIVATE GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS)
