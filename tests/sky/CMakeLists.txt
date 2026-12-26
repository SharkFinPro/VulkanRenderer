project("sky")

add_executable(${PROJECT_NAME} main.cpp
  SkyPresets.h
  ../common/gui.h)

target_link_libraries(${PROJECT_NAME} PRIVATE VulkanEngine)
