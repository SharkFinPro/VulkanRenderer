project("walkingCrowd")

add_executable(${PROJECT_NAME} main.cpp
  Character.h
  CrowdReport.h
  Walk.h
  ../common/gui.h)

target_link_libraries(${PROJECT_NAME} PRIVATE VulkanEngine)
