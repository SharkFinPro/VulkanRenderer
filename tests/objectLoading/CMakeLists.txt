project("objectLoading")

add_executable(${PROJECT_NAME} main.cpp
  AllocationCheck.cpp
  AllocationCheck.h
  ../common/gui.h)

target_link_libraries(${PROJECT_NAME} PRIVATE VulkanEngine)