#ifndef PARTICLESIMULATION_CHECKS_H
#define PARTICLESIMULATION_CHECKS_H

#include <string>

// Prints PASS or FAIL and counts the failures (main.cpp)
void expect(bool condition,
            const std::string& what);

[[nodiscard]] int failureCount();

#endif
