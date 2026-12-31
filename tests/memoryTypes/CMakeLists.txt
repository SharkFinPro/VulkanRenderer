project("memoryTypes")

add_executable(${PROJECT_NAME} main.cpp)

# Engine headers include each other from source/
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# Vulkan headers only: the check never calls into the loader. Imported targets are directory-scoped, so find it here.
find_package(Vulkan REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE Vulkan::Headers)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VULKAN_HPP_NO_STRUCT_CONSTRUCTORS
  VULKAN_HPP_DISPATCH_LOADER_DYNAMIC
)
