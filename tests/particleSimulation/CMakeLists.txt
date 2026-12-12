project("particleSimulation")

add_executable(${PROJECT_NAME} main.cpp
  Bounds.cpp
  Bounds.h
  Checks.h
  Motion.cpp
  Motion.h
  Profile.cpp
  Profile.h)

target_link_libraries(${PROJECT_NAME} PRIVATE VulkanEngine)
