#ifndef PARTICLESIMULATION_ROOMSCENE_H
#define PARTICLESIMULATION_ROOMSCENE_H

// A still camera on snow falling over a room with one window, seen from outside or, with inside, from in the room
// toward the window. With volumes the room is an exclusion volume, so no snow shows in it; without, it falls through
// the roof. Fixed 1/60 s steps. Runs until the window closes.
void runRoomScene(bool raster,
                  bool inside,
                  bool volumes);

#endif
