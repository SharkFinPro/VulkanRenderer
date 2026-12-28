#ifndef VKE_TWO_SIDED_GLSL
#define VKE_TWO_SIDED_GLSL

// How the object shaders light both sides of a two-sided object. The front of a triangle is its counter-clockwise side,
// which its vertex normals point to; a mirroring model matrix turns the winding around on screen but not the normals. So
// the vertex shader hands a mirrored object's normal on reversed, and the fragment shader then turns every normal of a
// back face. Only the two-sided pipeline variants (PipelineManager) set the constant, and the rest compiles out. These are
// macros, so that each stage expands only its own; the vertex one needs SceneData.glsl.
layout(constant_id = 0) const bool isTwoSided = false;

#define isMirroredTwoSided(object) (isTwoSided && (objects[object].flags & objectMirroredFlag) != 0u)

#define twoSidedVertexNormal(normal, object) (isMirroredTwoSided(object) ? -(normal) : (normal))

#define twoSidedFragmentNormal(normal) (isTwoSided && !gl_FrontFacing ? -(normal) : (normal))

#endif
