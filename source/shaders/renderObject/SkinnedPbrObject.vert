#version 450

// The skinned PBR vertex stage. It does not skin: posing happens once per frame
// in shaders/compute/SkinVertices.comp and the posed normal is measured in
// SmoothNormals.comp, both writing the buffer this stage reads. The ray tracing
// hit shader reads that same buffer, so the two paths cannot disagree about
// where the surface is or which way it faces.
//
// The bone attributes are still declared because the vertex layout is shared
// with pipelines that do use them; here they are unused.

layout(set = 0, binding = 0) uniform Transform {
  mat4 model;
  mat4 view;
  mat4 proj;
} transform;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in uvec4 inBoneIds;
layout(location = 4) in vec4 inBoneWeights;
layout(location = 5) in vec4 inTangent;
layout(location = 6) in float inOcclusion;
layout(location = 7) in float inFlexResponse;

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
  fragNormal = normalMatrix * normalize(inNormal);
  fragTangent = vec4(normalMatrix * normalize(inTangent.xyz), inTangent.w);

  gl_Position = transform.proj * transform.view * transform.model * vec4(inPosition, 1.0);
}
