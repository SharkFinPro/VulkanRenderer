// The material of the object pipeline, set 1, as the forward and the G-buffer fragment shaders read it
layout(set = 1, binding = 0) uniform sampler2D texSampler;
layout(set = 1, binding = 1) uniform sampler2D specSampler;

void sampleObjectMaterial(vec2 texCoord, out vec3 color, out vec3 specColor)
{
  color = texture(texSampler, texCoord).rgb;
  specColor = texture(specSampler, texCoord).rgb;
}
