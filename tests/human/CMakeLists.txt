project("human")

add_executable(${PROJECT_NAME} main.cpp
  AnimationPlayer.cpp
  AnimationPlayer.h
  LimbCollision.cpp
  LimbCollision.h
  ../common/gui.h)

target_link_libraries(${PROJECT_NAME} PRIVATE VulkanEngine)
