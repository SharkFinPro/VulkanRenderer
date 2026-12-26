project("lightBuffers")

# Header-only; included by repo-relative path
add_executable(${PROJECT_NAME} main.cpp Allocations.cpp)

# The headers include their siblings by paths rooted at source/, which the engine target exports
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
