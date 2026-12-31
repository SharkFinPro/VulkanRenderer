project("blueNoise")

# Header-only; the dither math shader is compiled as C++
add_executable(${PROJECT_NAME} main.cpp)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# The shipped noise texture, read at run time
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_BLUE_NOISE_ASSET="${CMAKE_CURRENT_SOURCE_DIR}/../../source/assets/noise/blueNoise.064.tex")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
