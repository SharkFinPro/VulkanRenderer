project("fog")

# Header-only; included by repo-relative path. Engine headers include each other by paths rooted at source/.
add_executable(${PROJECT_NAME} main.cpp)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# The files whose constants, expressions and uniform block the C++ side must match, read at run time
set(PIPELINES ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/pipelines)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_FOG_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/Fog.glsl"
  VKE_FOG_INJECT_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/FogInject.glsl"
  VKE_FOG_INJECT_COMP="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/FogInject.comp"
  VKE_FOG_INJECT_TRACED_COMP="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/FogInjectTraced.comp"
  VKE_FOG_INTEGRATE_COMP="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/FogIntegrate.comp"
  VKE_FOG_SAMPLE_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/FogSample.glsl"
  VKE_FOG_APPLY_FRAG="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/FogApply.frag"
  VKE_PIPELINE_STATES_H="${PIPELINES}/implementations/common/GraphicsPipelineStates.h")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
