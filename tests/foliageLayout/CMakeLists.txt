project("foliageLayout")

# Header-only; included by repo-relative path
add_executable(${PROJECT_NAME} main.cpp)

# The shaders whose constants and layouts the C++ side must match, read at run time
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_SWORDFERN_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/foliage/Swordfern.glsl"
  VKE_SWORDFERN_COMP="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/foliage/Swordfern.comp"
  VKE_FOLIAGE_VERTEX_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/foliage/FoliageVertex.glsl")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
