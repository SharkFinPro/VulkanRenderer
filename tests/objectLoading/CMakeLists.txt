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
  ModelFileCheck.cpp
  ModelFileCheck.h
  ReleaseCheck.cpp
  ReleaseCheck.h
  ResidencyCheck.cpp
  ResidencyCheck.h
  TexelCheck.cpp
  TexelCheck.h
  ../common/ModelFile.h
  ../common/gui.h)

target_link_libraries(${PROJECT_NAME} PRIVATE VulkanEngine)