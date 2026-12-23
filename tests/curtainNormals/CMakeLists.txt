project("curtainNormals")

add_executable(${PROJECT_NAME} main.cpp)

# The wave is compiled into the check, and the shaders around it are read at run time
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_CURTAIN_VERT="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/renderObject/Curtain.vert"
  VKE_CURTAIN_DISPLACEMENT_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/common/CurtainDisplacement.glsl"
  VKE_CURTAIN_FRAG="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/renderObject/Curtain.frag"
  VKE_BUMPY_CURTAIN_FRAG="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/renderObject/BumpyCurtain.frag")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
