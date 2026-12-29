// Texels with less alpha than this are cut out of the textured plane (s_texturedPlaneAlphaCutoff, PipelineTypes.h); a
// cut-out object's own cutoff is ObjectData.alphaCutoff.
const float ALPHA_CUTOFF = 0.5;

// Set for the alpha cutout variants of the pipelines that draw render objects, which discard below the object's cutoff
layout(constant_id = 1) const bool isAlphaCutout = false;
