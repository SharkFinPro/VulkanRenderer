#version 450

// Matches StandardObject.vert's outputs exactly so the same fragment shaders
// can be paired with it.
//
// Posing already happened: shaders/compute/SkinVertices.comp writes the posed
// vertices this stage reads, so blending the palette again here would apply the
// pose twice. The bone attributes stay declared because the vertex layout is
// shared with unposed draws, and are unused.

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

layout(location = 0) out vec3 fragPos;
layout(location = 1) out vec2 fragTexCoord;
layout(location = 2) out vec3 fragNormal;

void main()
{
  fragPos = vec3(transform.model * vec4(inPosition, 1.0));
  fragTexCoord = inTexCoord;
  fragNormal = mat3(transpose(inverse(transform.model))) * normalize(inNormal);

  gl_Position = transform.proj * transform.view * transform.model * vec4(inPosition, 1.0);
}
