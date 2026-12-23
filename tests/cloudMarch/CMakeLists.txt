project("cloudMarch")

# Header-only; the shader is compiled as C++
add_executable(${PROJECT_NAME} main.cpp)

# The shaders the check includes and reads as text
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_RAY_TRACING_SHADERS="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/rayTracing")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
