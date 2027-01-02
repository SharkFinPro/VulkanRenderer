#include "../common/SceneData.glsl"
#include "../common/VelocityData.glsl"
#include "../skinning/SkinMotion.glsl"
#include "../common/TwoSided.glsl"

// The G-buffer pass for the objects the standard object pipeline draws

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;

// Clip positions from the unjittered view-projections, interpolated and divided per fragment
layout(location = 0) out vec4 currentClip;
layout(location = 1) out vec4 previousClip;
layout(location = 2) out vec2 fragTexCoord;
layout(location = 3) out vec3 fragNormal;
#ifdef VKE_GBUFFER_REFLECTIVITY
layout(location = 4) flat out float fragReflectivity;
layout(location = 6) flat out float fragLodError;
#endif
layout(location = 5) flat out float fragAlphaCutoff;

void main()
{
  const uint object = objectSlot();
  const vec4 position = vec4(inPosition, 1.0);

  currentClip = velocityCamera.viewProjection * (objects[object].model * position);
  previousClip = velocityCamera.previousViewProjection * (previousModels[object] *
                                                          vec4(previousPosition(inPosition, object), 1.0));
  fragTexCoord = transformTextureCoord(inTexCoord, objects[object].textureTransform);
  fragAlphaCutoff = objects[object].alphaCutoff;
  fragNormal = twoSidedVertexNormal(mat3(objects[object].normalMatrix) * inNormal, object);
#ifdef VKE_GBUFFER_REFLECTIVITY
  fragReflectivity = objects[object].reflectivity;
  fragLodError = objectLodError(object) * abs(scene.proj[1][1]);
#endif

  // As StandardObject.vert computes it, so the depths agree with the scene pass's
  gl_Position = scene.proj * scene.view * objects[object].model * vec4(inPosition, 1.0);
}
