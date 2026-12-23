project("lightShading")

# Compiles the shader's own shading functions as C++; included by repo-relative path
add_executable(${PROJECT_NAME} main.cpp)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# The shaders scanned for light results built outside the shared function, read at run time
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
