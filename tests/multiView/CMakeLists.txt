project("multiView")

add_executable(${PROJECT_NAME} main.cpp
  applicationInput.h
  applicationView.h
  ../common/gui.h)

target_link_libraries(${PROJECT_NAME} PRIVATE VulkanEngine)
