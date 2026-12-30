project("mipChain")

find_package(Threads REQUIRED)

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
add_executable(${PROJECT_NAME}
  main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/cache/CacheDirectory.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/cache/CacheFile.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/cache/DerivedDataCache.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/cache/RegularFile.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/textures/BlockCompression.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/textures/ImageFile.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/textures/MipCache.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/textures/MipChain.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/utilities/JobPool.cpp
)

# A small committed image, whose decoded texels are checked
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VKE_CHECKER_IMAGE="${CMAKE_CURRENT_SOURCE_DIR}/../assets/textures/checker.png"
)

target_link_libraries(${PROJECT_NAME} PRIVATE Threads::Threads)

# The engine sources compiled here include each other by paths rooted at source/, which the engine target exports
target_include_directories(${PROJECT_NAME} PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source
  ${VKE_STB_INCLUDE_DIR}
)
