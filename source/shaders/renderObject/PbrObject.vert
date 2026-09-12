#version 450

// StandardObject.vert plus a tangent passthrough, for normal-mapped PBR.

layout(set = 0, binding = 0) uniform Transform {
  mat4 model;
  mat4 view;
  mat4 proj;
} transform;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 5) in vec4 inTangent;
layout(location = 6) in float inOcclusion;

layout(location = 0) out vec3 fragPos;
layout(location = 1) out vec2 fragTexCoord;
layout(location = 2) out vec3 fragNormal;
layout(location = 3) out vec4 fragTangent;
layout(location = 4) out float fragOcclusion;

void main()
{
  mat3 normalMatrix = mat3(transpose(inverse(transform.model)));

  fragPos = vec3(transform.model * vec4(inPosition, 1.0));
  fragTexCoord = inTexCoord;
  fragOcclusion = inOcclusion;
  fragNormal = normalMatrix * inNormal;
  // Handedness is a sign, not a direction, so it passes through untransformed.
  fragTangent = vec4(normalMatrix * inTangent.xyz, inTangent.w);

  gl_Position = transform.proj * transform.view * transform.model * vec4(inPosition, 1.0);
}
