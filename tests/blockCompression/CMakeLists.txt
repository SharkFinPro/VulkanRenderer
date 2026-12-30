project("blockCompression")

find_package(Threads REQUIRED)

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
set(ENGINE_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/../../source)
set(ASSETS_SOURCES ${ENGINE_SOURCES}/components/assets)

add_executable(${PROJECT_NAME}
  main.cpp
  BlockDecoder.h
  ${ASSETS_SOURCES}/cache/CacheDirectory.cpp
  ${ASSETS_SOURCES}/cache/CacheFile.cpp
  ${ASSETS_SOURCES}/cache/DerivedDataCache.cpp
  ${ASSETS_SOURCES}/cache/RegularFile.cpp
  ${ASSETS_SOURCES}/textures/BlockCompression.cpp
  ${ASSETS_SOURCES}/textures/ImageFile.cpp
  ${ASSETS_SOURCES}/textures/MipCache.cpp
  ${ASSETS_SOURCES}/textures/MipChain.cpp
  ${ENGINE_SOURCES}/utilities/JobPool.cpp
)

# Vulkan headers only, for the formats: the check never calls into the loader. Imported targets are directory-scoped, so
# find it here.
find_package(Vulkan REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE Threads::Threads Vulkan::Headers)
target_compile_definitions(${PROJECT_NAME} PRIVATE
  VULKAN_HPP_NO_STRUCT_CONSTRUCTORS
  VULKAN_HPP_DISPATCH_LOADER_DYNAMIC
)

target_include_directories(${PROJECT_NAME} PRIVATE
  ${ENGINE_SOURCES}
  ${VKE_STB_INCLUDE_DIR}
)
