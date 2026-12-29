project("textureScroll")

add_executable(${PROJECT_NAME} main.cpp)

# The files under test, relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built
# through FetchContent. TextureTransform.glsl is included as C++; the other shaders are read at run time.
set(SHADERS ${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source ${SHADERS}/common)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_SHADERS="${SHADERS}"
  VKE_RENDERER_3D="${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/renderingManager/renderer3D")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
