project("memoryBudget")

add_executable(${PROJECT_NAME} main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/logicalDevice/DeferredDestructionQueue.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/logicalDevice/MemoryShortage.cpp)

target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# The reclaimer is held to the thread that made it, which a second thread checks
find_package(Threads REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE Threads::Threads)
