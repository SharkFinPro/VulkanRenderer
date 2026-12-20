project("exposure")

# Header-only; included by repo-relative path. Engine headers include each other by paths rooted at source/.
add_executable(${PROJECT_NAME} main.cpp)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# The shader files whose constants the C++ side must match, read at run time
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_EXPOSURE_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/Exposure.glsl"
  VKE_TONEMAP_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/Tonemap.glsl"
  VKE_TONEMAP_FRAG="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/Tonemap.frag"
  VKE_EXPOSURE_HISTOGRAM_COMP="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/ExposureHistogram.comp"
  VKE_EXPOSURE_AVERAGE_COMP="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/ExposureAverage.comp")
