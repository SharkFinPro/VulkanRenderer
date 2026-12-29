#ifndef VKE_TEXTURE_TRANSFORM_GLSL
#define VKE_TEXTURE_TRANSFORM_GLSL

// An object's texture offset, scale and scroll (RenderObject::setTextureOffset and its neighbors): uv * scale + offset,
// where the transform holds the scale in xy and the offset, scroll included, in zw. Every pass that samples the object's
// texture goes through this, so that they agree. In the subset GLSL and GLM share: the textureScroll check compiles it.
vec2 transformTextureCoord(vec2 uv, vec4 transform)
{
  return uv * vec2(transform.x, transform.y) + vec2(transform.z, transform.w);
}

#endif
