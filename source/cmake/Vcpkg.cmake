# Included by the top-level CMakeLists.txt before project(), because a toolchain file is read by project().
#
# vcpkg's own toolchain aborts the configure when its manifest install fails. The install is therefore run here first,
# and the toolchain is set only when it succeeded, so a failure leaves every package to FetchContent.

# The vcpkg triplet to build for, or an empty string when it cannot be told (the build then uses FetchContent).
# CMAKE_HOST_SYSTEM_PROCESSOR is not set yet at this point, so the architecture comes from the environment or uname.
function(vke_vcpkg_triplet out)
  if (VCPKG_TARGET_TRIPLET)
    set(${out} "${VCPKG_TARGET_TRIPLET}" PARENT_SCOPE)
    return()
  endif()

  if (DEFINED ENV{VCPKG_DEFAULT_TRIPLET} AND NOT "$ENV{VCPKG_DEFAULT_TRIPLET}" STREQUAL "")
    set(${out} "$ENV{VCPKG_DEFAULT_TRIPLET}" PARENT_SCOPE)
    return()
  endif()

  if (CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
    # The architecture the compiler environment targets (vcvars sets VSCMD_ARG_TGT_ARCH), else the machine's
    if (CMAKE_GENERATOR_PLATFORM STREQUAL "Win32")
      set(arch x86)
    elseif (CMAKE_GENERATOR_PLATFORM STREQUAL "ARM64")
      set(arch arm64)
    elseif (CMAKE_GENERATOR_PLATFORM STREQUAL "x64")
      set(arch x64)
    elseif (DEFINED ENV{VSCMD_ARG_TGT_ARCH})
      set(arch "$ENV{VSCMD_ARG_TGT_ARCH}")
    elseif ("$ENV{PROCESSOR_ARCHITECTURE}" STREQUAL "ARM64")
      set(arch arm64)
    else()
      set(arch x64)
    endif()
    set(${out} "${arch}-windows" PARENT_SCOPE)
    return()
  endif()

  execute_process(COMMAND uname -m OUTPUT_VARIABLE machine OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if (machine MATCHES "^(aarch64|arm64)$")
    set(arch arm64)
  elseif (machine STREQUAL "x86_64")
    set(arch x64)
  else()
    set(${out} "" PARENT_SCOPE)
    return()
  endif()

  # Dynamic, so the libraries match the engine's shared build; the static Linux and macOS defaults would not
  if (CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    set(${out} "${arch}-linux-dynamic" PARENT_SCOPE)
  elseif (CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    set(${out} "${arch}-osx-dynamic" PARENT_SCOPE)
  else()
    set(${out} "" PARENT_SCOPE)
  endif()
endfunction()

# Returns "" on success, else the reason vcpkg cannot be used
function(vke_vcpkg_install root triplet out)
  if (CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
    set(executable "${root}/vcpkg.exe")
    set(bootstrap "${root}/bootstrap-vcpkg.bat")
  else()
    set(executable "${root}/vcpkg")
    set(bootstrap "${root}/bootstrap-vcpkg.sh")
  endif()

  if (DEFINED VCPKG_INSTALLED_DIR)
    set(installRoot "${VCPKG_INSTALLED_DIR}")
  else()
    set(installRoot "${CMAKE_BINARY_DIR}/vcpkg_installed")
  endif()

  # Skip the install when nothing it depends on changed since it last succeeded
  set(stampFile "${CMAKE_BINARY_DIR}/vke-vcpkg-install.stamp")
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg.json" manifest)
  string(SHA256 stamp "${manifest}|${triplet}|${root}|${installRoot}|${VCPKG_INSTALL_OPTIONS}|${VCPKG_OVERLAY_PORTS}|${VCPKG_OVERLAY_TRIPLETS}")
  if (EXISTS "${stampFile}" AND IS_DIRECTORY "${installRoot}/${triplet}")
    file(READ "${stampFile}" previousStamp)
    if (previousStamp STREQUAL stamp)
      set(${out} "" PARENT_SCOPE)
      return()
    endif()
  endif()

  if (NOT EXISTS "${executable}")
    message(STATUS "Bootstrapping vcpkg before install")
    set(bootstrapLog "${CMAKE_BINARY_DIR}/vcpkg-bootstrap.log")
    execute_process(COMMAND "${bootstrap}" ${VCPKG_BOOTSTRAP_OPTIONS}
      OUTPUT_FILE "${bootstrapLog}" ERROR_FILE "${bootstrapLog}" RESULT_VARIABLE result)
    if (NOT result EQUAL 0 OR NOT EXISTS "${executable}")
      set(${out} "bootstrapping vcpkg failed, see ${bootstrapLog}" PARENT_SCOPE)
      return()
    endif()
  endif()

  set(arguments)
  foreach(port IN LISTS VCPKG_OVERLAY_PORTS)
    list(APPEND arguments "--overlay-ports=${port}")
  endforeach()
  foreach(overlayTriplet IN LISTS VCPKG_OVERLAY_TRIPLETS)
    list(APPEND arguments "--overlay-triplets=${overlayTriplet}")
  endforeach()
  if (VCPKG_HOST_TRIPLET)
    list(APPEND arguments "--host-triplet=${VCPKG_HOST_TRIPLET}")
  endif()

  message(STATUS "Running vcpkg install")
  execute_process(
    COMMAND "${executable}" install
      --triplet "${triplet}"
      --vcpkg-root "${root}"
      "--x-wait-for-lock"
      "--x-manifest-root=${CMAKE_CURRENT_SOURCE_DIR}"
      "--x-install-root=${installRoot}"
      ${arguments}
      ${VCPKG_INSTALL_OPTIONS}
    OUTPUT_VARIABLE log
    ERROR_VARIABLE log
    RESULT_VARIABLE result
    ECHO_OUTPUT_VARIABLE
    ECHO_ERROR_VARIABLE
  )

  set(logFile "${CMAKE_BINARY_DIR}/vcpkg-manifest-install.log")
  file(WRITE "${logFile}" "${log}")
  if (NOT result EQUAL 0)
    set(${out} "vcpkg install failed, see ${logFile}" PARENT_SCOPE)
    return()
  endif()

  message(STATUS "Running vcpkg install - done")
  file(WRITE "${stampFile}" "${stamp}")
  set(${out} "" PARENT_SCOPE)
endfunction()

# vcpkg cannot be used. In a build directory that already uses it the cached toolchain stays active, so packages
# would resolve against the previous, stale vcpkg_installed: always an error. Otherwise an error when it is required,
# else a warning and FetchContent.
function(vke_vcpkg_unavailable reason)
  if (VKE_VCPKG_TOOLCHAIN_SET)
    message(FATAL_ERROR "${reason}. This build directory already uses vcpkg, so it cannot fall back to FetchContent. "
      "Fix the problem or configure a fresh build directory, with -DVKE_USE_VCPKG=OFF if you do not want vcpkg.")
  endif()
  if (VKE_VCPKG_REQUIRED)
    message(FATAL_ERROR "${reason}, and VKE_VCPKG_REQUIRED is ON.")
  endif()
  message(WARNING "${reason}. Building dependencies from source with FetchContent.")
endfunction()

function(vke_setup_vcpkg)
  if (NOT DEFINED ENV{VCPKG_ROOT} OR NOT EXISTS "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake")
    if (VKE_VCPKG_TOOLCHAIN_SET OR VKE_VCPKG_REQUIRED)
      vke_vcpkg_unavailable("VKE_USE_VCPKG is ON but VCPKG_ROOT does not name a vcpkg clone")
    endif()
    return()
  endif()

  # A toolchain this module set is revisited on every configure, since the manifest may have changed; one the user
  # passed is left alone.
  if (DEFINED CMAKE_TOOLCHAIN_FILE AND NOT VKE_VCPKG_TOOLCHAIN_SET)
    return()
  endif()

  vke_vcpkg_triplet(triplet)
  if (triplet STREQUAL "")
    vke_vcpkg_unavailable("The vcpkg triplet for this host is unknown (pass -DVCPKG_TARGET_TRIPLET=<triplet>)")
    return()
  endif()

  vke_vcpkg_install("$ENV{VCPKG_ROOT}" "${triplet}" failure)
  if (failure)
    vke_vcpkg_unavailable("${failure}")
    return()
  endif()
  set(VCPKG_TARGET_TRIPLET "${triplet}" CACHE STRING "vcpkg triplet")
  set(CMAKE_TOOLCHAIN_FILE "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" CACHE FILEPATH "vcpkg toolchain")
  set(VKE_VCPKG_TOOLCHAIN_SET ON CACHE INTERNAL "The vcpkg toolchain was set by the engine's CMakeLists.txt")

  # Installed above, so the toolchain must not install again
  set(VCPKG_MANIFEST_INSTALL OFF CACHE BOOL "Install the dependencies listed in your manifest" FORCE)

  set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg.json")
endfunction()

vke_setup_vcpkg()
