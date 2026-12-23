project("rayCone")

add_executable(${PROJECT_NAME} main.cpp)

# The shader compiled as C++ is included by a path rooted at source/
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# The hit shaders the check reads at run time
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_RAY_TRACING_SHADERS="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/rayTracing")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
