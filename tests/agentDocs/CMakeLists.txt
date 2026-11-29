project("agentDocs")

add_executable(${PROJECT_NAME} main.cpp)

# The docs are read at run time. Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root
# when built through FetchContent
target_compile_definitions(${PROJECT_NAME} PRIVATE VKE_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/../..")
