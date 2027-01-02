project("rigBones")

# The header alone in a directory of its own, so that including any other header of the repository does not compile
set(isolatedDir "${CMAKE_CURRENT_BINARY_DIR}/include")
set(header "VulkanEngine/components/assets/objects/RigBones.h")
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/objects/RigBones.h
  ${isolatedDir}/${header} COPYONLY)

add_executable(${PROJECT_NAME} main.cpp)

# Replaces the inherited repository root
set_target_properties(${PROJECT_NAME} PROPERTIES INCLUDE_DIRECTORIES "${isolatedDir}")
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)
