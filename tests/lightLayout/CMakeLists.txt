project("lightLayout")

# Header-only; included by repo-relative path
add_executable(${PROJECT_NAME} main.cpp)

# The engine builds with this define; GLM reads it only the first time any of its headers is included.
target_compile_definitions(${PROJECT_NAME} PRIVATE GLM_FORCE_DEPTH_ZERO_TO_ONE)

# The shader whose structs the C++ ones must match, read at run time
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_LIGHTING_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/common/Lighting.glsl")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)

# The header includes its siblings by paths rooted at source/, which the engine target exports
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
