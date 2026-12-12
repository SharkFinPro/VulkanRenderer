#ifndef PARTICLESIMULATION_PROFILE_H
#define PARTICLESIMULATION_PROFILE_H

#include <source/EngineConfig.h>
#include <cstdint>

// The window and rendering settings of every particleSimulation run (main.cpp)
[[nodiscard]] vke::EngineConfig createParticleEngineConfig(bool raster);

// Simulates and draws 100,000 live particles for frames frames after a warmup and prints the GPU time of the particle
// compute pass, of the particle draw and of the whole frame, with the CPU frame time and the alive count.
void runParticleProfile(bool raster,
                        uint32_t frames);

#endif
