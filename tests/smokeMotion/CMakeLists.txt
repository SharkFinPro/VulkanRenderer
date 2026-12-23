project("smokeMotion")

add_executable(${PROJECT_NAME} main.cpp)

# The shader functions are compiled into the check, and the shader that calls them is read at run time. Relative to
# this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_SMOKE_COMP="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/Smoke.comp")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
