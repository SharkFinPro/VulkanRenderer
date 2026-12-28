project("memorySuballocator")

add_executable(${PROJECT_NAME} main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/logicalDevice/MemorySuballocator.cpp)

target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
