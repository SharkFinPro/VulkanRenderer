#ifndef PARTICLESIMULATION_FOGSCENE_H
#define PARTICLESIMULATION_FOGSCENE_H

// A still scene to look at or capture, filling the window: dense fog, a black wall over the left half and the sky over
// the right. Near the camera, mirrored over both, stand an opaque alpha blended particle above, an additive one below
// and a depth tested line between them. Each takes the fog of its own distance, so the alpha blended core and the line
// look the same over the wall and over the sky, and the additive particle adds the same to both. Runs until the window
// closes.
void runFogScene(bool raster);

#endif
