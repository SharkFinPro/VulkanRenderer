#ifndef VKE_TESTS_TEXTURERESIDENCY_CHECK_H
#define VKE_TESTS_TEXTURERESIDENCY_CHECK_H

#include <string>

// Counts a check, and prints the name of one that fails
void check(bool condition,
           const std::string& name);

// What the draws need of a texture: TextureDemand.h and UvDensity.h
void checkDemand();

// The same over the slots of a frame at once: SlotDemand.h
void checkSlotDemands();

// What the planner makes of it, on a device that is only simulated: ResidencyPlanner.h
void checkPlanner();

// The same while the budget, the limits and the memory change: what it counts and how it recovers
void checkPressureChanges();

// What it takes away at once, between frames
void checkReclaim();

// The same for thousands of textures: how soon they are attended to
void checkManyTextures();

// The same while some of the textures take several times as much until they are converted
void checkConversion();

#endif //VKE_TESTS_TEXTURERESIDENCY_CHECK_H
