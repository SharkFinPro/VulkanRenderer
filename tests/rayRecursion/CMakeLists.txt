project("rayRecursion")

# Header-only; included by repo-relative path
add_executable(${PROJECT_NAME} main.cpp)

# The shaders whose recursion guards the check reads at run time
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_RAY_TRACING_SHADERS="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/rayTracing")
