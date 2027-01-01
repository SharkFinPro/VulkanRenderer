project("lodSelection")

find_package(Threads REQUIRED)

add_executable(${PROJECT_NAME}
  main.cpp
  SlotLevels.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/utilities/JobPool.cpp
)

# LodError.glsl is included as C++, and the shaders that read or write the error are read at run time. Relative to this
# file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent.
set(SHADERS ${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source ${SHADERS}/common)
target_compile_definitions(${PROJECT_NAME} PRIVATE GLM_FORCE_DEPTH_ZERO_TO_ONE VKE_SHADER_DIR="${SHADERS}")

target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only Threads::Threads)
