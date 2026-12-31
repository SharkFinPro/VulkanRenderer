project("lightLayout")

# Header-only; included by repo-relative path
add_executable(${PROJECT_NAME} main.cpp)

# The engine builds with this define; GLM reads it only the first time any of its headers is included.
target_compile_definitions(${PROJECT_NAME} PRIVATE GLM_FORCE_DEPTH_ZERO_TO_ONE)

# The shaders whose structs and blocks the C++ ones must match, read at run time
set(VKE_SHADERS "${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders")
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_LIGHTING_GLSL="${VKE_SHADERS}/common/Lighting.glsl"
  VKE_SCENE_LIGHTING_GLSL="${VKE_SHADERS}/common/SceneLighting.glsl"
  VKE_LIGHT_WALK_GLSL="${VKE_SHADERS}/common/LightWalk.glsl"
  VKE_FOLIAGE_SHADING_GLSL="${VKE_SHADERS}/foliage/FoliageShading.glsl"
  VKE_HIT_LIGHTS_GLSL="${VKE_SHADERS}/rayTracing/HitLights.glsl"
  VKE_SMOKE_VERT="${VKE_SHADERS}/Smoke.vert")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)

# The header includes its siblings by paths rooted at source/, which the engine target exports
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
