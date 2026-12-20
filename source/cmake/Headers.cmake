function(install_headers)
  if (NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL ${CMAKE_SOURCE_DIR}/source)
    set(mirrorDir "${CMAKE_CURRENT_SOURCE_DIR}/include/VulkanEngine")

    file(GLOB_RECURSE headers RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
    list(FILTER headers EXCLUDE REGEX "^include/")

    # Compare content, not timestamps: file(COPY) takes a copy written in the same second as its source as current
    foreach(header IN LISTS headers)
      cmake_path(GET header PARENT_PATH headerDir)
      file(MAKE_DIRECTORY "${mirrorDir}/${headerDir}")
      file(COPY_FILE "${CMAKE_CURRENT_SOURCE_DIR}/${header}" "${mirrorDir}/${header}" ONLY_IF_DIFFERENT)
    endforeach()

    # A deleted or moved header must not shadow its replacement
    file(GLOB_RECURSE mirrored RELATIVE "${mirrorDir}" "${mirrorDir}/*.h")
    foreach(header IN LISTS mirrored)
      if (NOT header IN_LIST headers)
        file(REMOVE "${mirrorDir}/${header}")
      endif()
    endforeach()

    message(STATUS "Headers installed to ${mirrorDir}")
  endif()
endfunction()

install_headers()
