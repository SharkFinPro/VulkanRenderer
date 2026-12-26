project("lightTiles")

# Header-only; included by repo-relative path
add_executable(${PROJECT_NAME} main.cpp)

# The engine builds with this define; GLM reads it only the first time any of its headers is included.
target_compile_definitions(${PROJECT_NAME} PRIVATE GLM_FORCE_DEPTH_ZERO_TO_ONE)

# The shader include is compiled into the check; its users are read at run time
set(VKE_SHADERS "${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders")
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_LIGHT_TILES_COMP="${VKE_SHADERS}/lighting/LightTiles.comp"
  VKE_LIGHT_TILE_DEBUG_FRAG="${VKE_SHADERS}/post/LightTileDebug.frag"
  VKE_LIGHT_WALK_GLSL="${VKE_SHADERS}/common/LightWalk.glsl"
  VKE_FOG_INJECT_COMP="${VKE_SHADERS}/post/FogInject.comp"
  VKE_RENDERING_MANAGER_CPP="${VKE_SHADERS}/../components/renderingManager/RenderingManager.cpp")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)

# The headers include their siblings by paths rooted at source/, which the engine target exports
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
