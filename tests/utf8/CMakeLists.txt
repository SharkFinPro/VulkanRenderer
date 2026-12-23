project("utf8")

# Relative to this file rather than CMAKE_SOURCE_DIR, which is the consumer's root when built through FetchContent
add_executable(${PROJECT_NAME}
  main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../../source/components/assets/fonts/Utf8.cpp
)

# AddressSanitizer turns a read past the end of the input into a failure. It is set for this directory only, and left
# out where the toolchain cannot link it.
if (MSVC)
  # /RTC is not allowed together with AddressSanitizer
  string(REGEX REPLACE "[/-]RTC[1csu]+" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
  set(sanitizeCompile /fsanitize=address /Zi)
  set(sanitizeLink /INCREMENTAL:NO /DEBUG)
else()
  set(sanitizeCompile -fsanitize=address)
  set(sanitizeLink -fsanitize=address)
endif()

include(CheckCXXSourceCompiles)
list(JOIN sanitizeCompile " " CMAKE_REQUIRED_FLAGS)
set(CMAKE_REQUIRED_LINK_OPTIONS ${sanitizeLink})
check_cxx_source_compiles("int main() { return 0; }" VKE_HAS_ADDRESS_SANITIZER)

if (VKE_HAS_ADDRESS_SANITIZER)
  target_compile_options(${PROJECT_NAME} PRIVATE ${sanitizeCompile})
  target_link_options(${PROJECT_NAME} PRIVATE ${sanitizeLink})
endif()
