// Building this is the check: RigBones.h compiles with glm and the standard library alone
#include <VulkanEngine/components/assets/objects/RigBones.h>

// Some systems have Vulkan's headers on the default include path
#ifdef VK_VERSION_1_0
#error "RigBones.h must not include Vulkan"
#endif

int main()
{
  return vke::BoneTransform {} == vke::BoneTransform {} ? 0 : 1;
}
