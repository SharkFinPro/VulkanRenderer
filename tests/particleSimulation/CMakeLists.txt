project("particleSimulation")

add_executable(${PROJECT_NAME} main.cpp
  Profile.cpp
  Profile.h)

target_link_libraries(${PROJECT_NAME} PRIVATE VulkanEngine)
