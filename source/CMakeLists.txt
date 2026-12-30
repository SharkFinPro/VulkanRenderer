project(VulkanEngine)

# Set project-wide options
set(BUILD_SHARED_LIBS ON)

# Include modular CMake files
include(cmake/Assets.cmake)
include(cmake/CompileShaders.cmake)
include(cmake/Dependencies.cmake)
include(cmake/Sources.cmake)

# The macOS custom decoration backend is Objective-C++
if (APPLE)
  enable_language(OBJCXX)
endif()

# Create the main library
add_library(${PROJECT_NAME} ${VULKAN_ENGINE_SOURCES})

target_compile_definitions(${PROJECT_NAME} PUBLIC
  VULKAN_HPP_NO_STRUCT_CONSTRUCTORS
  VULKAN_HPP_DISPATCH_LOADER_DYNAMIC
  VULKAN_HPP_HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS
  # Vulkan clips depth to 0..1, not OpenGL's -1..1. Defined for every translation unit, and publicly so code
  # built against the engine agrees, because GLM reads it only the first time any of its headers is included.
  GLM_FORCE_DEPTH_ZERO_TO_ONE
)

# Parse the heavy, stable third-party and standard headers once per build instead of once per source file.
# The tests reuse this header, so the library drops its <target>_EXPORTS define (nothing reads it; symbols are
# exported by WINDOWS_EXPORT_ALL_SYMBOLS) to keep its compile definitions the same as theirs.
set_target_properties(${PROJECT_NAME} PROPERTIES DEFINE_SYMBOL "")
target_precompile_headers(${PROJECT_NAME} PRIVATE
  <vulkan/vulkan_raii.hpp>
  <glm/vec3.hpp>
  <glm/mat4x4.hpp>
  <array>
  <memory>
  <stdexcept>
  <string>
  <vector>
)

# Link dependencies
target_link_libraries(${PROJECT_NAME} PUBLIC ${VULKAN_ENGINE_LINK_LIBRARIES})

# Only one source uses meshoptimizer. What compiling against it takes stays off the engine's precompiled header, which the
# tests share and the compiler accepts only with equal definitions.
target_link_libraries(${PROJECT_NAME} PRIVATE $<LINK_ONLY:meshoptimizer::meshoptimizer>)
set_source_files_properties(components/assets/objects/ModelLod.cpp PROPERTIES
  SKIP_PRECOMPILE_HEADERS ON
  INCLUDE_DIRECTORIES $<TARGET_PROPERTY:meshoptimizer::meshoptimizer,INTERFACE_INCLUDE_DIRECTORIES>
  COMPILE_DEFINITIONS $<TARGET_PROPERTY:meshoptimizer::meshoptimizer,INTERFACE_COMPILE_DEFINITIONS>
)

# The custom decoration backends call the window system directly (components/window/chrome/)
if (WIN32)
  target_link_libraries(${PROJECT_NAME} PRIVATE comctl32 dwmapi)
elseif (APPLE)
  target_link_libraries(${PROJECT_NAME} PRIVATE "-framework AppKit")
  # The precompiled header is C++ only; built without ARC, like GLFW
  set_source_files_properties(components/window/chrome/CocoaWindowChrome.mm PROPERTIES
    SKIP_PRECOMPILE_HEADERS ON
    COMPILE_OPTIONS "-fno-objc-arc"
  )
  set_target_properties(${PROJECT_NAME} PROPERTIES OBJCXX_STANDARD 23 OBJCXX_STANDARD_REQUIRED ON)
else ()
  find_package(X11 REQUIRED)
  target_link_libraries(${PROJECT_NAME} PRIVATE X11::X11)
endif ()
target_include_directories(${PROJECT_NAME} PUBLIC ${VULKAN_ENGINE_INCLUDE_DIRECTORIES})

# Engine files include each other by paths rooted at this directory (components/..., utilities/...), never "../".
# Exported so a consumer that compiles through the header copies resolves them to short, real paths.
target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# Add shader compilation dependency
add_dependencies(${PROJECT_NAME} Shaders)

# Handle header installation for library usage
include(cmake/Headers.cmake)