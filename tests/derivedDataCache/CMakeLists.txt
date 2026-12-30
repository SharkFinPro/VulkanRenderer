project("derivedDataCache")

find_package(Threads REQUIRED)

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
set(ASSETS_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets)

add_executable(${PROJECT_NAME}
  main.cpp
  Checks.h
  ${ASSETS_SOURCES}/cache/CacheFile.cpp
  ${ASSETS_SOURCES}/cache/DerivedDataCache.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/utilities/JobPool.cpp
)

target_link_libraries(${PROJECT_NAME} PRIVATE Threads::Threads)

# The engine sources compiled here include each other by paths rooted at source/, which the engine target exports
target_include_directories(${PROJECT_NAME} PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source
)
