# Writes SceneColor.inl for a check that compiles shaders/common/SceneColor.glsl as C++: its specialization constant is a
# variable there, so the check runs the real functions with both values. Included after the target is added.
set(sceneColorGlsl ${CMAKE_CURRENT_LIST_DIR}/../../source/shaders/common/SceneColor.glsl)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${sceneColorGlsl})
file(READ ${sceneColorGlsl} sceneColorSource)
string(REPLACE "layout(constant_id = 16) const bool lightsInLinearSpace" "bool lightsInLinearSpace" sceneColorCpp
       "${sceneColorSource}")

if (sceneColorCpp STREQUAL sceneColorSource)
  message(FATAL_ERROR "The lighting space constant was not found in ${sceneColorGlsl}")
endif ()

string(REPLACE "#include \"SrgbTransfer.glsl\"" "" sceneColorCpp "${sceneColorCpp}")
file(CONFIGURE OUTPUT SceneColor.inl CONTENT "${sceneColorCpp}" @ONLY)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
