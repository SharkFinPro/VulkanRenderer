project("slotChanges")

# Header-only; included by repo-relative path. Engine headers include each other by paths rooted at source/.
add_executable(${PROJECT_NAME} main.cpp)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
find_package(Threads REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only Threads::Threads)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_RENDER_OBJECT="${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/RenderObject.cpp"
  VKE_RENDER_OBJECT_HEADER="${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/RenderObject.h")
