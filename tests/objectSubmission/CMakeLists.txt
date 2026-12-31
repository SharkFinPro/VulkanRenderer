project("objectSubmission")

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
add_executable(${PROJECT_NAME}
  main.cpp
  Allocations.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/renderingManager/renderer3D/SubmittedObjects.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/renderingManager/renderer3D/ObjectBatch.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/renderingManager/renderer3D/DrawRun.cpp
)
# Engine headers include each other by paths rooted at source/
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
