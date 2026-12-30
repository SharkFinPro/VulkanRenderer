project("objectLoading")

add_executable(${PROJECT_NAME} main.cpp
  AllocationCheck.cpp
  AllocationCheck.h
  CompressionCheck.cpp
  CompressionCheck.h
  GeometryCheck.cpp
  GeometryCheck.h
  MipCheck.cpp
  MipCheck.h
  ResidencyCheck.cpp
  ResidencyCheck.h
  ../common/ModelFile.h
  ../common/gui.h)

target_link_libraries(${PROJECT_NAME} PRIVATE VulkanEngine)