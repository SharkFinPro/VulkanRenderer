#include "Pipeline.h"
#include "components/logicalDevice/LogicalDevice.h"
#include <string>
#include <utility>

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

  void Pipeline::retire(LogicalDevice& logicalDevice)
  {
    // A pair's second member goes first: the pipeline before its layout
    logicalDevice.retireHandles(std::pair(std::move(m_pipelineLayout), std::move(m_pipeline)));
  }

} // namespace vke
