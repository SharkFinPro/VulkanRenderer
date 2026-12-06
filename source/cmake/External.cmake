include(FetchContent)

# With a vcpkg toolchain, glm, glfw, assimp and freetype are looked up with find_package first and built from source
# here only when that finds nothing; vcpkg.json pins the same versions as the tags below (a headless check keeps them
# equal). Without a toolchain nothing is looked up, so a system copy is never picked up by accident. GLOBAL makes the
# imported targets visible to tests/, a sibling of source/.
# glfw is looked up only where the manifest lists it: on Linux the vcpkg port builds X11 only, so the fetched build
# (X11 and Wayland) is used, and a system libglfw3-dev must not stand in for it.
if (VCPKG_TOOLCHAIN)
  if (NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(VKE_GLFW_FIND_ARGS FIND_PACKAGE_ARGS NAMES glfw3 CONFIG GLOBAL)
  endif()
  set(VKE_GLM_FIND_ARGS FIND_PACKAGE_ARGS CONFIG GLOBAL)
  set(VKE_ASSIMP_FIND_ARGS FIND_PACKAGE_ARGS CONFIG GLOBAL)
  set(VKE_FREETYPE_FIND_ARGS FIND_PACKAGE_ARGS CONFIG GLOBAL)
endif()

# GLFW
set(GLFW_BUILD_EXAMPLES OFF)
set(GLFW_BUILD_TESTS OFF)
set(GLFW_BUILD_DOCS OFF)
FetchContent_Declare(
  glfw
  GIT_REPOSITORY https://github.com/glfw/glfw.git
  GIT_TAG 3.4
  GIT_SHALLOW TRUE
  ${VKE_GLFW_FIND_ARGS}
)

# GLM
FetchContent_Declare(
  glm
  GIT_REPOSITORY https://github.com/g-truc/glm.git
  GIT_TAG 1.0.1
  GIT_SHALLOW TRUE
  ${VKE_GLM_FIND_ARGS}
)

# Assimp
set(ASSIMP_NO_EXPORT ON)
set(ASSIMP_BUILD_TESTS OFF)
set(ASSIMP_INSTALL OFF)
set(ASSIMP_INSTALL_PDB OFF)
set(ASSIMP_BUILD_ASSIMP_VIEW OFF)
set(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT OFF)
set(ASSIMP_BUILD_ALL_EXPORTERS_BY_DEFAULT OFF)
set(ASSIMP_BUILD_GLTF_IMPORTER ON)
set(ASSIMP_BUILD_OBJ_IMPORTER ON)
FetchContent_Declare(
  assimp
  GIT_REPOSITORY https://github.com/assimp/assimp.git
  GIT_TAG v6.0.2
  GIT_SHALLOW TRUE
  ${VKE_ASSIMP_FIND_ARGS}
)

# stb and imgui stay on FetchContent: imgui tracks the docking branch head and the engine compiles its GLFW and
# Vulkan backends itself, and stb is header-only at master, so neither has a build cost vcpkg would save.
# STB
FetchContent_Declare(
  stb
  GIT_REPOSITORY https://github.com/nothings/stb
  GIT_TAG master
  GIT_SHALLOW TRUE
)

# imgui
FetchContent_Declare(
  imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG docking
  GIT_SHALLOW TRUE
)

# Freetype
FetchContent_Declare(
  freetype
  GIT_REPOSITORY https://github.com/freetype/freetype.git
  GIT_TAG VER-2-14-1
  GIT_SHALLOW TRUE
  ${VKE_FREETYPE_FIND_ARGS}
)

FetchContent_MakeAvailable(
  glfw
  glm
  assimp
  stb
  imgui
  freetype
)

# FetchContent sets <name>_SOURCE_DIR only for what it fetched; anything else was found by find_package
foreach(dependency glfw glm assimp freetype)
  if (DEFINED ${dependency}_SOURCE_DIR)
    message(STATUS "${dependency}: fetched with FetchContent")
  else()
    message(STATUS "${dependency}: found with find_package")
  endif()
endforeach()

# Ensure GLFW's X11 dependencies are properly linked on Linux (only a fetched glfw needs it; vcpkg's has its own)
if(UNIX AND NOT APPLE AND DEFINED glfw_SOURCE_DIR)
  find_package(X11 REQUIRED)
  target_link_libraries(glfw INTERFACE ${X11_LIBRARIES})
endif()

add_library(imgui STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp
)

set_target_properties(imgui PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_link_libraries(imgui PUBLIC
  Vulkan::Vulkan
  glfw
)
target_include_directories(imgui PUBLIC
  ${imgui_SOURCE_DIR}
)