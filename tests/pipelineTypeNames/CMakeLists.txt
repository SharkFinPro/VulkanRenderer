project("pipelineTypeNames")

# Header-only; included by repo-relative path
add_executable(${PROJECT_NAME} main.cpp)

# An enumerator with no case in pipelineTypeName fails the build, wherever it sits in the enum
if (MSVC)
  target_compile_options(${PROJECT_NAME} PRIVATE /we4062)
else ()
  target_compile_options(${PROJECT_NAME} PRIVATE -Werror=switch)
endif ()
