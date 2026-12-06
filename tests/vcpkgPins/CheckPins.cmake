# Headless check, run with cmake -P: vcpkg.json must pin each dependency to the version External.cmake fetches, so the
# vcpkg and FetchContent paths build the same library. Pass -DVKE_REPO_ROOT=<repo root>.

file(READ "${VKE_REPO_ROOT}/vcpkg.json" manifest)
file(READ "${VKE_REPO_ROOT}/source/cmake/External.cmake" external)

set(failures "")

# Overrides that pin a port's own dependency rather than a library External.cmake fetches. The assimp 6.0.2 port links
# the minizip target of minizip 1.3.1, which later minizip ports no longer define.
set(transitiveOverrides minizip)

# The FetchContent name of a vcpkg port
function(fetchContentName port out)
  if (port STREQUAL "glfw3")
    set(${out} glfw PARENT_SCOPE)
  else()
    set(${out} ${port} PARENT_SCOPE)
  endif()
endfunction()

# The GIT_TAG of a FetchContent_Declare, as a plain version: a leading v and the VER-1-2-3 form are normalized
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
  set(${out} "${tag}" PARENT_SCOPE)
endfunction()

string(JSON overrideCount LENGTH "${manifest}" overrides)
set(overridden "")
math(EXPR lastOverride "${overrideCount} - 1")
foreach(index RANGE ${lastOverride})
  string(JSON port GET "${manifest}" overrides ${index} name)
  string(JSON pinned GET "${manifest}" overrides ${index} version)
  list(APPEND overridden "${port}")

  if (port IN_LIST transitiveOverrides)
    continue()
  endif()

  fetchContentName("${port}" name)
  fetchContentVersion("${name}" fetched)
  if (fetched STREQUAL "")
    string(APPEND failures "no FetchContent_Declare(${name} ... GIT_TAG ...) for the ${port} override\n")
  elseif (port STREQUAL "freetype" AND pinned STREQUAL "2.14.3" AND fetched STREQUAL "2.14.1")
    # vcpkg's versions database has no 2.14.1, so 2.14.3 is the closest. This exception holds only for exactly these
    # two values: a bump on either side fails until both match again.
  elseif (NOT pinned STREQUAL fetched)
    string(APPEND failures "${port}: vcpkg.json pins ${pinned} but External.cmake fetches ${fetched}\n")
  endif()
endforeach()

string(JSON dependencyCount LENGTH "${manifest}" dependencies)
math(EXPR lastDependency "${dependencyCount} - 1")
foreach(index RANGE ${lastDependency})
  string(JSON type TYPE "${manifest}" dependencies ${index})
  if (type STREQUAL "STRING")
    string(JSON port GET "${manifest}" dependencies ${index})
  else()
    string(JSON port GET "${manifest}" dependencies ${index} name)
  endif()

  if (NOT port IN_LIST overridden)
    string(APPEND failures "dependency ${port} has no override in vcpkg.json\n")
  endif()
endforeach()

if (failures)
  message(FATAL_ERROR "vcpkg.json and External.cmake disagree:\n${failures}")
endif()

message(STATUS "vcpkg.json overrides match External.cmake")
