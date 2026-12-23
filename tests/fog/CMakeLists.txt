project("fog")

# Header-only; included by repo-relative path. Engine headers include each other by paths rooted at source/.
add_executable(${PROJECT_NAME} main.cpp)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# The shader files whose constants and uniform block the C++ side must match, read at run time
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_FOG_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/Fog.glsl"
  VKE_FOG_APPLY_COMP="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/FogApply.comp"
  VKE_FOG_INTEGRATE_COMP="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/FogIntegrate.comp")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
