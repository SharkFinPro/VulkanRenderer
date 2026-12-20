project("velocity")

# Header-only; included by repo-relative path. Engine headers include each other by paths rooted at source/.
add_executable(${PROJECT_NAME} main.cpp)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# The shader files whose constants, blocks and push blocks the C++ side must match, read at run time
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_VELOCITY_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/common/Velocity.glsl"
  VKE_VELOCITY_DATA_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/common/VelocityData.glsl"
  VKE_VELOCITY_DEBUG_FRAG="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/post/VelocityDebug.frag"
  VKE_VELOCITY_SWORDFERN_VERT="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/foliage/VelocitySwordfern.vert"
  VKE_VELOCITY_CURTAIN_VERT="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/renderObject/VelocityCurtain.vert"
  VKE_CURTAIN_DISPLACEMENT_GLSL="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/common/CurtainDisplacement.glsl")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
target_compile_definitions(${PROJECT_NAME} PRIVATE GLM_FORCE_DEPTH_ZERO_TO_ONE)
