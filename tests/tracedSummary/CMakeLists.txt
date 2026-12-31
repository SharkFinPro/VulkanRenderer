project("tracedSummary")

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
add_executable(${PROJECT_NAME}
  main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../objectSubmission/Allocations.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/renderingManager/renderer3D/SubmittedObjects.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/renderingManager/renderer3D/ObjectBatch.cpp
)
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)

# Engine headers include each other by paths rooted at source/
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# The source whose setters the check reads
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_RENDER_OBJECT="${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/RenderObject.cpp")
