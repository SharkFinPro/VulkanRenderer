#version 450
#extension GL_GOOGLE_include_directive : require
#include "../common/SceneData.glsl"

layout(triangles) in;
layout(triangle_strip, max_vertices = 9) out;

layout(push_constant) uniform PushConstants {
    float wiggle;
};

layout(location = 0) in vec3 fragPos[];
layout(location = 1) in vec2 fragTexCoord[];
layout(location = 2) in vec3 fragNormal[];
layout(location = 3) flat in uint fragMirrored[];

layout(location = 0) out vec3 gsFragPos;
layout(location = 1) out vec2 gsTexCoord;
layout(location = 2) out vec3 gsNormal;

void EmitVertexModified(int i, float expansionFactor)
{
    vec3 pos = fragPos[i] + fragNormal[i] * sin(fragPos[i].x * 3.0 + wiggle * 5.0) * expansionFactor;

    gsFragPos = pos;
    gsTexCoord = fragTexCoord[i];
    gsNormal = fragMirrored[i] != 0u ? -fragNormal[i] : fragNormal[i];

    gl_Position = scene.proj * scene.view * vec4(pos, 1.0);
    EmitVertex();
}

void main()
{
    for (int i = 0; i < 3; i++)
    {
        float tension = abs(sin(fragPos[i].x * 0.5) * wiggle);

        //    float expansionFactor = 0.1 * snake.wiggle; // Controls how much the geometry expands
        float expansionFactor = 0.2 * tension; // Controls how much the geometry expands

        EmitVertexModified(i, expansionFactor);
    }
    EndPrimitive();
}
