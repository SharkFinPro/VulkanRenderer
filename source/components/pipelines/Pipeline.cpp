#include "Pipeline.h"
#include "components/logicalDevice/LogicalDevice.h"
#include <string>

namespace vke {

  void Pipeline::setDebugName(const LogicalDevice& logicalDevice,
                              const std::string_view name) const
  {
    if (!logicalDevice.debugUtilsEnabled())
    {
      return;
    }

    if (*m_pipeline)
    {
      logicalDevice.setObjectName(*m_pipeline, name);
    }

    if (*m_pipelineLayout)
    {
      logicalDevice.setObjectName(*m_pipelineLayout, std::string(name) + " layout");
    }
  }

} // namespace vke
