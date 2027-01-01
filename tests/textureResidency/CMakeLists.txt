project("textureResidency")

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
set(ENGINE_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

add_executable(${PROJECT_NAME}
  main.cpp
  Conversion.cpp
  Demand.cpp
  Device.cpp
  Many.cpp
  Pressure.cpp
  Reclaim.cpp
  Simulation.cpp
  SlotDemands.cpp
  ${ENGINE_SOURCES}/components/assets/residency/ResidencyPlanner.cpp
  ${ENGINE_SOURCES}/utilities/Frustum.cpp
)

target_include_directories(${PROJECT_NAME} PRIVATE ${ENGINE_SOURCES})
target_compile_definitions(${PROJECT_NAME} PRIVATE GLM_FORCE_DEPTH_ZERO_TO_ONE)

target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
