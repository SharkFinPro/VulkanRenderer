include(FetchContent)

# With a vcpkg toolchain, glm, glfw, assimp, freetype, meshoptimizer, imgui and stb are looked up with find_package
# first and built from source here only when that finds nothing; vcpkg.json pins the same versions as the tags below (a
# headless check keeps them equal). Without a toolchain nothing is looked up, so a system copy is never picked up by
# accident. GLOBAL makes the imported targets visible to tests/, a sibling of source/. glfw is looked up only where the
# manifest lists it: on Linux the vcpkg port builds X11 only, so the fetched build (X11 and Wayland) is used, and a
# system libglfw3-dev must not stand in for it. imgui follows glfw, whose backend it builds against.
if (VCPKG_TOOLCHAIN)
  if (NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(VKE_GLFW_FIND_ARGS FIND_PACKAGE_ARGS NAMES glfw3 CONFIG GLOBAL)
    set(VKE_IMGUI_FIND_ARGS FIND_PACKAGE_ARGS CONFIG GLOBAL)
  endif()
  set(VKE_GLM_FIND_ARGS FIND_PACKAGE_ARGS CONFIG GLOBAL)
  set(VKE_ASSIMP_FIND_ARGS FIND_PACKAGE_ARGS CONFIG GLOBAL)
  set(VKE_FREETYPE_FIND_ARGS FIND_PACKAGE_ARGS CONFIG GLOBAL)
  set(VKE_MESHOPTIMIZER_FIND_ARGS FIND_PACKAGE_ARGS CONFIG GLOBAL)
endif()

# GLFW
set(GLFW_BUILD_EXAMPLES OFF)
set(GLFW_BUILD_TESTS OFF)
set(GLFW_BUILD_DOCS OFF)
FetchContent_Declare(
  glfw
  GIT_REPOSITORY https://github.com/glfw/glfw.git
  GIT_TAG 3.5.1
  GIT_SHALLOW TRUE
  ${VKE_GLFW_FIND_ARGS}
)

# GLM
FetchContent_Declare(
  glm
  GIT_REPOSITORY https://github.com/g-truc/glm.git
  GIT_TAG 1.0.3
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
  GIT_TAG v6.0.6
  GIT_SHALLOW TRUE
  ${VKE_ASSIMP_FIND_ARGS}
)

# stb has no release tags, so the fetched copy is pinned to the commit the vcpkg stb port builds:
# vcpkg stb 2026-08-02 2c980bb59875b0d32144a71867fbdebb2f77cd20
# (the date vcpkg.json overrides and the GIT_TAG below; vcpkgPins checks both). Bump them together, and
# s_mipChainVersion (MipChain.h) and s_blockCompressionVersion (BlockCompression.h) with them, since what it decodes and
# compresses is kept on the user's disk. There is no GIT_SHALLOW: a shallow fetch of a commit that is no longer the
# branch tip fails on GitHub. The port is a find module (Stb_INCLUDE_DIR), which FIND_PACKAGE_ARGS cannot call, so it is
# looked up below instead.
# STB
FetchContent_Declare(
  stb
  GIT_REPOSITORY https://github.com/nothings/stb
  GIT_TAG 2c980bb59875b0d32144a71867fbdebb2f77cd20
)

# imgui, the docking branch at a release tag (the vcpkg port's docking-experimental feature builds the same source)
FetchContent_Declare(
  imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG v1.93.1-docking
  GIT_SHALLOW TRUE
  ${VKE_IMGUI_FIND_ARGS}
)

# The port's vulkan-binding feature would install vcpkg's Vulkan loader, which find_package(Vulkan) then prefers to the
# SDK, so the Vulkan backend is compiled from the same tag instead. Only fetched when the port supplies imgui.
FetchContent_Declare(
  imgui_backends
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG v1.93.1-docking
  GIT_SHALLOW TRUE
)

# Freetype
FetchContent_Declare(
  freetype
  GIT_REPOSITORY https://github.com/freetype/freetype.git
  GIT_TAG VER-2-15-0
  GIT_SHALLOW TRUE
  ${VKE_FREETYPE_FIND_ARGS}
)

# meshoptimizer
set(MESHOPT_INSTALL OFF)
FetchContent_Declare(
  meshoptimizer
  GIT_REPOSITORY https://github.com/zeux/meshoptimizer.git
  GIT_TAG v1.3
  GIT_SHALLOW TRUE
  ${VKE_MESHOPTIMIZER_FIND_ARGS}
)

FetchContent_MakeAvailable(
  glfw
  glm
  assimp
  imgui
  freetype
  meshoptimizer
)

unset(Stb_FOUND)
if (VCPKG_TOOLCHAIN)
  find_package(Stb)
endif()
if (NOT Stb_FOUND)
  FetchContent_MakeAvailable(stb)
endif()

# FetchContent sets <name>_SOURCE_DIR only for what it fetched; anything else was found by find_package
foreach(dependency glfw glm assimp freetype meshoptimizer imgui stb)
  if (DEFINED ${dependency}_SOURCE_DIR)
    message(STATUS "${dependency}: fetched with FetchContent")
  else()
    message(STATUS "${dependency}: found with find_package")
  endif()
endforeach()

# stb is headers only: where they are, however it was supplied. Cached so a host application can read it too.
if (Stb_FOUND)
  set(VKE_STB_INCLUDE_DIR "${Stb_INCLUDE_DIR}" CACHE INTERNAL "Directory with the stb headers")
elseif (DEFINED stb_SOURCE_DIR)
  set(VKE_STB_INCLUDE_DIR "${stb_SOURCE_DIR}" CACHE INTERNAL "Directory with the stb headers")
else()
  message(FATAL_ERROR "stb was neither fetched nor found")
endif()

# Ensure GLFW's X11 dependencies are properly linked on Linux (only a fetched glfw needs it; vcpkg's has its own)
if(UNIX AND NOT APPLE AND DEFINED glfw_SOURCE_DIR)
  find_package(X11 REQUIRED)
  target_link_libraries(glfw INTERFACE ${X11_LIBRARIES})
endif()

# A fetched meshoptimizer is a static library, which goes into the engine's shared one, and has only the short name
if (NOT TARGET meshoptimizer::meshoptimizer)
  set_target_properties(meshoptimizer PROPERTIES POSITION_INDEPENDENT_CODE ON)
  add_library(meshoptimizer::meshoptimizer ALIAS meshoptimizer)
endif()

# The vcpkg port (docking-experimental, glfw-binding) brings its own imgui::imgui target and the GLFW backend; the Vulkan
# backend is compiled here from the same tag. A fetched imgui is compiled here with both backends. Either way
# <imgui_impl_vulkan.h> and <imgui_impl_glfw.h> are found, and `imgui` is what the engine links.
if (TARGET imgui::imgui)
  FetchContent_MakeAvailable(imgui_backends)

  add_library(imgui_vulkan_backend STATIC
    ${imgui_backends_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp
  )
  set_target_properties(imgui_vulkan_backend PROPERTIES POSITION_INDEPENDENT_CODE ON)
  target_link_libraries(imgui_vulkan_backend PUBLIC
    imgui::imgui
    Vulkan::Vulkan
  )
  target_include_directories(imgui_vulkan_backend PUBLIC
    ${imgui_backends_SOURCE_DIR}/backends
  )

  add_library(imgui INTERFACE)
  target_link_libraries(imgui INTERFACE imgui::imgui imgui_vulkan_backend)
else()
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
    ${imgui_SOURCE_DIR}/backends
  )
endif()
