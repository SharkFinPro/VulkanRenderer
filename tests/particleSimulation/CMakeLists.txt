project("particleSimulation")

add_executable(${PROJECT_NAME} main.cpp
  Bounds.cpp
  Bounds.h
  Checks.h
  Exclusion.cpp
  Exclusion.h
  Finish.cpp
  Finish.h
  FogScene.cpp
  FogScene.h
  Motion.cpp
  Motion.h
  Profile.cpp
  Profile.h
  RoomScene.cpp
  RoomScene.h
  Sort.cpp
  Sort.h)

target_link_libraries(${PROJECT_NAME} PRIVATE VulkanEngine)
