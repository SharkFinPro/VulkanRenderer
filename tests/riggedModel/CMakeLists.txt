project("riggedModel")

add_executable(${PROJECT_NAME} main.cpp
  FrameReport.h
  Sleeves.h
  ../common/gui.h)

target_link_libraries(${PROJECT_NAME} PRIVATE VulkanEngine)
