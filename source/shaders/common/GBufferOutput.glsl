// The outputs of the G-buffer fragment shaders, in the order of GBufferTarget's attachments
// (renderingManager/GBuffer.h).
#include "GBufferNormal.glsl"
#include "Velocity.glsl"

layout(location = 0) out vec2 outVelocity;
layout(location = 1) out vec4 outColor;
layout(location = 2) out vec4 outSpecular;
layout(location = 3) out vec2 outNormal;

// normal is the unit shading normal in world space
void writeGBuffer(vec2 velocity, vec3 color, vec3 specColor, vec3 normal)
{
  outVelocity = velocity;
  outColor = vec4(color, 1.0); // Alpha marks the pixel's lighting as deferred
  outSpecular = vec4(specColor, 1.0);
  outNormal = encodeNormal(normal);
}
