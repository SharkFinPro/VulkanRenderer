#include "MemoryShortage.h"
#include <iomanip>
#include <ostream>
#include <sstream>

namespace vke {

  namespace {

    struct Mebibytes {
      uint64_t bytes = 0;
    };

    std::ostream& operator<<(std::ostream& stream,
                             const Mebibytes size)
    {
      return stream << static_cast<double>(size.bytes) / (1024.0 * 1024.0) << " MiB";
    }

  } // namespace

  std::string describeMemoryShortage(const MemoryShortage& shortage)
  {
    std::ostringstream message;

    message << std::fixed << std::setprecision(1)
            << "No memory for " << (shortage.image ? "an image" : "a buffer") << " of "
            << Mebibytes { shortage.requestBytes } << " (" << (shortage.deviceLocal ? "device-local" : "host-visible")
            << "): the engine's resources use " << Mebibytes { shortage.engineUsedBytes } << " of the "
            << Mebibytes { shortage.engineReservedBytes } << " it allocated (" << shortage.allocationCount << " of "
            << shortage.maxAllocationCount << " allocations), and " << Mebibytes { shortage.usageBytes }
            << " of device-local memory is in use against a budget of " << Mebibytes { shortage.budgetBytes };

    return message.str();
  }

} // namespace vke
