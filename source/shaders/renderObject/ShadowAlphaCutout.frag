#version 450

// Depth only, with holes where the texture is clear, so the shadow has the shape of the cut-out surface

layout(set = 1, binding = 0) uniform sampler2D texSampler;

layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) flat in float fragAlphaCutoff;

void main()
{
  if (texture(texSampler, fragTexCoord).a < fragAlphaCutoff)
  {
    discard;
  }
}
