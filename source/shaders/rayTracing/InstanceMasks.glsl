#ifndef VKE_INSTANCE_MASKS_GLSL
#define VKE_INSTANCE_MASKS_GLSL

// The bits of a TLAS instance mask. Bit 7 marks an instance that casts traced shadows, and shadow rays use it as their
// cull mask. Bits 0..6 are the view classes that see the instance; a view's rays carry its class bit (the camera block's
// cullMask, then payload.cullMask for the rays a hit shader traces). Must equal s_shadowCasterInstanceMask in
// renderer3D/RayViewClasses.h, which the viewMasks check compares.
const uint shadowCasterMask = 0x80u;

#endif
