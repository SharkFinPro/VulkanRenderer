project("temporal")

# Header-only; included by repo-relative path. Engine headers include each other by paths rooted at source/.
add_executable(${PROJECT_NAME} main.cpp)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# The shader files whose constants and push block the C++ side must match, read at run time
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_TEMPORAL_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/Temporal.glsl"
  VKE_TEMPORAL_RESOLVE_FRAG="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/TemporalResolve.frag")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
target_compile_definitions(${PROJECT_NAME} PRIVATE GLM_FORCE_DEPTH_ZERO_TO_ONE)
