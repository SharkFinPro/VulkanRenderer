project("tracedChanges")

# Header-only; included by repo-relative path. Engine headers include each other by paths rooted at source/.
add_executable(${PROJECT_NAME} main.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../objectSubmission/Allocations.cpp)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
