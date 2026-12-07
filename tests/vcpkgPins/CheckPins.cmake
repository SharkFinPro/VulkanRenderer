# Headless check, run with cmake -P: vcpkg.json must pin each dependency to the version External.cmake fetches, so the
# vcpkg and FetchContent paths build the same library. Pass -DVKE_REPO_ROOT=<repo root>.

# cmake -P starts with no policies set, and CMake 3.x would then reject if(IN_LIST).
cmake_minimum_required(VERSION 3.27)

file(READ "${VKE_REPO_ROOT}/vcpkg.json" manifest)
file(READ "${VKE_REPO_ROOT}/source/cmake/External.cmake" external)

set(failures "")

# Overrides that pin a port's own dependency rather than a library External.cmake fetches. None now.
set(transitiveOverrides "")

# The FetchContent name of a vcpkg port
function(fetchContentName port out)
  if (port STREQUAL "glfw3")
    set(${out} glfw PARENT_SCOPE)
  else()
    set(${out} ${port} PARENT_SCOPE)
  endif()
endfunction()

# The vcpkg port of a FetchContent name
function(portName name out)
  if (name STREQUAL "glfw")
    set(${out} glfw3 PARENT_SCOPE)
  else()
    set(${out} ${name} PARENT_SCOPE)
  endif()
endfunction()

# The GIT_TAG of a FetchContent_Declare, as a plain version: a leading v, the VER-1-2-3 form and a -docking suffix
# (imgui's docking branch tags) are normalized
function(fetchContentVersion name out)
  string(REGEX MATCH "FetchContent_Declare\\([ \t\r\n]*${name}[ \t\r\n][^)]*GIT_TAG[ \t]+([^ \t\r\n)]+)" matched "${external}")
  if (NOT matched)
    set(${out} "" PARENT_SCOPE)
    return()
  endif()

  set(tag "${CMAKE_MATCH_1}")
  if (tag MATCHES "^VER-(.*)$")
    string(REPLACE "-" "." tag "${CMAKE_MATCH_1}")
  elseif (tag MATCHES "^v(.*)$")
    set(tag "${CMAKE_MATCH_1}")
  endif()
  string(REGEX REPLACE "-docking$" "" tag "${tag}")
  set(${out} "${tag}" PARENT_SCOPE)
endfunction()

# The ports in the manifest's dependencies
set(dependencies "")
string(JSON dependencyCount LENGTH "${manifest}" dependencies)
if (dependencyCount GREATER 0)
  math(EXPR lastDependency "${dependencyCount} - 1")
  foreach(index RANGE ${lastDependency})
    string(JSON type TYPE "${manifest}" dependencies ${index})
    if (type STREQUAL "STRING")
      string(JSON port GET "${manifest}" dependencies ${index})
    else()
      string(JSON port GET "${manifest}" dependencies ${index} name)
    endif()
    list(APPEND dependencies "${port}")
  endforeach()
endif()

# The ports in the manifest's overrides
set(overridden "")
string(JSON overrideCount LENGTH "${manifest}" overrides)
if (overrideCount GREATER 0)
  math(EXPR lastOverride "${overrideCount} - 1")
  foreach(index RANGE ${lastOverride})
    string(JSON port GET "${manifest}" overrides ${index} name)
    list(APPEND overridden "${port}")

    # stb has no release tags: vcpkg versions it by date, and External.cmake pins the commit that port builds. A
    # commit hash cannot be compared with a date, so External.cmake names the date in a comment ("vcpkg stb <date>").
    string(JSON stbDate ERROR_VARIABLE noDate GET "${manifest}" overrides ${index} version-date)
    if (NOT noDate)
      if (NOT port STREQUAL "stb")
        string(APPEND failures "${port}: only the stb override may use version-date
")
      elseif (NOT external MATCHES "vcpkg stb ${stbDate} ([0-9a-f]+)")
        string(APPEND failures "stb: vcpkg.json overrides version-date ${stbDate} but External.cmake does not name 'vcpkg stb ${stbDate} <commit>'
")
      else()
        fetchContentVersion(stb stbTag)
        if (NOT stbTag STREQUAL CMAKE_MATCH_1)
          string(APPEND failures "stb: External.cmake names commit ${CMAKE_MATCH_1} for vcpkg stb ${stbDate} but fetches ${stbTag}
")
        endif()
      endif()
      continue()
    endif()

    string(JSON pinned GET "${manifest}" overrides ${index} version)

    if (port IN_LIST transitiveOverrides)
      continue()
    endif()

    fetchContentName("${port}" name)
    fetchContentVersion("${name}" fetched)
    if (fetched STREQUAL "")
      string(APPEND failures "no FetchContent_Declare(${name} ... GIT_TAG ...) for the ${port} override\n")
    elseif (NOT pinned STREQUAL fetched)
      string(APPEND failures "${port}: vcpkg.json pins ${pinned} but External.cmake fetches ${fetched}\n")
    endif()
  endforeach()
endif()

foreach(port IN LISTS transitiveOverrides)
  if (NOT port IN_LIST overridden)
    string(APPEND failures "transitive override ${port} is not in vcpkg.json overrides\n")
  endif()
endforeach()

foreach(port IN LISTS dependencies)
  if (NOT port IN_LIST overridden)
    string(APPEND failures "dependency ${port} has no override in vcpkg.json\n")
  endif()
endforeach()

# The fetched imgui is the docking branch, so the port must build the same source: its docking-experimental feature.
# The GLFW backend comes from the port, but not vulkan-binding, whose Vulkan loader would shadow the SDK; the Vulkan
# backend is compiled from imgui_backends, which must be the same tag as imgui.
fetchContentVersion(imgui fetchedImgui)
fetchContentVersion(imgui_backends fetchedImguiBackends)
if (NOT external MATCHES "GIT_TAG[ 	]+v[0-9.]+-docking")
  string(APPEND failures "imgui: External.cmake must fetch a -docking tag
")
endif()
if (NOT fetchedImgui STREQUAL fetchedImguiBackends)
  string(APPEND failures "imgui_backends fetches ${fetchedImguiBackends} but imgui fetches ${fetchedImgui}
")
endif()

string(JSON dependencyCount2 LENGTH "${manifest}" dependencies)
math(EXPR lastDependency2 "${dependencyCount2} - 1")
foreach(index RANGE ${lastDependency2})
  string(JSON type TYPE "${manifest}" dependencies ${index})
  if (type STREQUAL "OBJECT")
    string(JSON port GET "${manifest}" dependencies ${index} name)
    if (port STREQUAL "imgui")
      string(JSON features GET "${manifest}" dependencies ${index} features)
      foreach(wanted docking-experimental glfw-binding)
        if (NOT features MATCHES "\"${wanted}\"")
          string(APPEND failures "the imgui dependency lacks the ${wanted} feature
")
        endif()
      endforeach()
      if (features MATCHES "vulkan-binding")
        string(APPEND failures "the imgui dependency must not use vulkan-binding: it installs vcpkg's Vulkan loader
")
      endif()
    endif()
  endif()
endforeach()

# A declare that is looked up through find_package (it carries a ${VKE_<NAME>_FIND_ARGS}) and a manifest dependency
# must go together: otherwise vcpkg installs a package nothing looks for, or find_package looks for one it never
# installed and may pick up a system copy.
set(lookedUp "")
string(REGEX MATCHALL "FetchContent_Declare\\([^)]*\\)" declares "${external}")
# stb is the exception: its port is a find module, which FIND_PACKAGE_ARGS cannot call, so External.cmake looks it up
# with find_package(Stb) itself.
if (external MATCHES "find_package\\(Stb\\)")
  list(APPEND lookedUp stb)
  if (NOT "stb" IN_LIST dependencies)
    string(APPEND failures "stb is looked up with find_package(Stb) but is not a vcpkg.json dependency
")
  endif()
endif()

foreach(declare IN LISTS declares)
  if (declare MATCHES "_FIND_ARGS" AND declare MATCHES "FetchContent_Declare\\([ \t\r\n]*([A-Za-z0-9_-]+)")
    portName("${CMAKE_MATCH_1}" port)
    list(APPEND lookedUp "${port}")
    if (NOT port IN_LIST dependencies)
      string(APPEND failures "${port} is looked up through find_package but is not a vcpkg.json dependency\n")
    endif()
  endif()
endforeach()

foreach(port IN LISTS dependencies)
  if (NOT port IN_LIST lookedUp)
    string(APPEND failures "dependency ${port} has no FetchContent_Declare with find arguments in External.cmake\n")
  endif()
endforeach()

if (failures)
  message(FATAL_ERROR "vcpkg.json and External.cmake disagree:\n${failures}")
endif()

message(STATUS "vcpkg.json overrides match External.cmake")
