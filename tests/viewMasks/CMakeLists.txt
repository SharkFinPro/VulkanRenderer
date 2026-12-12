project("viewMasks")

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
add_executable(${PROJECT_NAME}
  main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/renderingManager/renderer3D/DrawRun.cpp
)

# Engine files include each other by paths rooted at source/
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# The shaders whose instance mask constant the check compares
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_RAY_TRACING_SHADERS="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/rayTracing")
