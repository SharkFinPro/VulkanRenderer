project("exposure")

# Header-only; included by repo-relative path. Engine headers include each other by paths rooted at source/.
add_executable(${PROJECT_NAME} main.cpp)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)

# The shader files whose constants the C++ side must match, read at run time
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_EXPOSURE_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/Exposure.glsl"
  VKE_TONEMAP_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/Tonemap.glsl"
  VKE_TONEMAP_FRAG="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/Tonemap.frag"
  VKE_TONEMAP_BLOOM_FRAG="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/TonemapBloom.frag"
  VKE_EXPOSURE_HISTOGRAM_COMP="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/ExposureHistogram.comp"
  VKE_EXPOSURE_AVERAGE_COMP="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/ExposureAverage.comp")

# The shader's display mapping, compiled as C++ by the check, so it runs the real code
set(tonemapGlsl ${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/Tonemap.glsl)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${tonemapGlsl})
file(READ ${tonemapGlsl} tonemapSource)
string(REGEX MATCH "vec4 tonemapToDisplay\\([^{]*{[^}]*}" tonemapToDisplay "${tonemapSource}")

if (NOT tonemapToDisplay)
  message(FATAL_ERROR "tonemapToDisplay was not found in ${tonemapGlsl}")
endif ()

file(CONFIGURE OUTPUT TonemapToDisplay.inl CONTENT "${tonemapToDisplay}\n" @ONLY)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
