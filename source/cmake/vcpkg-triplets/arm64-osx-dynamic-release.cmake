# Release only, for builds that never use the debug libraries: it halves the vcpkg build time and cache size
include("${VCPKG_ROOT_DIR}/triplets/community/arm64-osx-dynamic.cmake")
set(VCPKG_BUILD_TYPE release)
