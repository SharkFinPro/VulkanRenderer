project("lightingSpace")

# Compiles the shaders' transfer functions and light shading as C++; included by repo-relative path
add_executable(${PROJECT_NAME} main.cpp)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# Its specialization constant as a variable, so the check compiles the real functions with both values
set(sceneColorGlsl ${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/common/SceneColor.glsl)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${sceneColorGlsl})
file(READ ${sceneColorGlsl} sceneColorSource)
string(REPLACE "layout(constant_id = 16) const bool lightsInLinearSpace" "bool lightsInLinearSpace" sceneColorCpp
       "${sceneColorSource}")

if (sceneColorCpp STREQUAL sceneColorSource)
  message(FATAL_ERROR "The lighting space constant was not found in ${sceneColorGlsl}")
endif ()

string(REPLACE "#include \"SrgbTransfer.glsl\"" "" sceneColorCpp "${sceneColorCpp}")
file(CONFIGURE OUTPUT SceneColor.inl CONTENT "${sceneColorCpp}" @ONLY)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_BINARY_DIR})

# The shaders scanned for the conversions of their colors, read at run time
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders")

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)

# Vulkan headers only, for the specialization info: the check never calls into the loader
find_package(Vulkan REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE Vulkan::Headers)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VULKAN_HPP_NO_STRUCT_CONSTRUCTORS
  VULKAN_HPP_DISPATCH_LOADER_DYNAMIC)
