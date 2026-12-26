#ifndef VKE_TESTS_SHADING_H
#define VKE_TESTS_SHADING_H

#include <source/components/renderingManager/ViewRules.h>
#include <string_view>

// Reads --deferred, which gives the app's views deferred shading (View::setShading); false for any other flag
inline bool parseShadingFlag(const std::string_view flag,
                             vke::ViewShading& shading)
{
  if (flag != "--deferred")
  {
    return false;
  }

  shading = vke::ViewShading::deferred;

  return true;
}

#endif //VKE_TESTS_SHADING_H
