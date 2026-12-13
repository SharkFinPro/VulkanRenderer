project("particleBounds")

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
add_executable(${PROJECT_NAME}
  main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/particleSystems/ParticleBounds.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/particleSystems/ParticleMotion.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/particleSystems/ParticleParams.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/particleSystems/ParticleEmitterDescription.cpp
)

# Engine files include each other by paths rooted at source/
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
