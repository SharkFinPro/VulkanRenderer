project("bloom")

# Header-only; included by repo-relative path. Engine headers include each other by paths rooted at source/.
add_executable(${PROJECT_NAME} main.cpp)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# The shader files whose constants and push blocks the C++ side must match, read at run time
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_BLOOM_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/Bloom.glsl"
  VKE_BLOOM_PREFILTER_FRAG="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/BloomPrefilter.frag"
  VKE_BLOOM_DOWNSAMPLE_FRAG="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/BloomDownsample.frag"
  VKE_BLOOM_UPSAMPLE_FRAG="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/BloomUpsample.frag"
  VKE_TONEMAP_BLOOM_FRAG="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/TonemapBloom.frag")
