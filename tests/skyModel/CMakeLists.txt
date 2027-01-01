project("skyModel")

# Header-only; the shader is compiled as C++. Engine headers include each other by paths rooted at source/.
add_executable(${PROJECT_NAME} main.cpp)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../source)

# Header-only: glm::glm is a shared library here (BUILD_SHARED_LIBS), which the engine does not use either
target_link_libraries(${PROJECT_NAME} PRIVATE glm::glm-header-only)

include(${CMAKE_CURRENT_SOURCE_DIR}/../common/SceneColor.cmake)

# Sky.glsl's function without its uniform block, which C++ cannot read
set(skyGlsl ${CMAKE_CURRENT_SOURCE_DIR}/../../source/shaders/common/Sky.glsl)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${skyGlsl})
file(READ ${skyGlsl} skySource)
string(REGEX MATCH "vec3 skyColor\\([^{]*{[^}]*}" skyColor "${skySource}")

if (NOT skyColor)
  message(FATAL_ERROR "skyColor was not found in ${skyGlsl}")
endif ()

file(CONFIGURE OUTPUT SkyColor.inl CONTENT "${skyColor}\n" @ONLY)
