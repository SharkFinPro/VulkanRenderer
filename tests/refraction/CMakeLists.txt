project("refraction")

add_executable(${PROJECT_NAME} main.cpp)

# The files under test, relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built
# through FetchContent. Refraction.glsl is included as C++; object.rchit is read at run time.
set(RAY_TRACING_SHADERS ${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/rayTracing)
target_include_directories(${PROJECT_NAME} PRIVATE ${RAY_TRACING_SHADERS})
target_compile_definitions(${PROJECT_NAME} PRIVATE VKE_OBJECT_RCHIT="${RAY_TRACING_SHADERS}/object.rchit")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
