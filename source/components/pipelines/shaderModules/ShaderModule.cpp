#include "ShaderModule.h"
#include "components/logicalDevice/LogicalDevice.h"
#include <fstream>

namespace vke {

  ShaderModule::ShaderModule(const std::shared_ptr<LogicalDevice>& logicalDevice,
                             const char* filename,
                             const vk::ShaderStageFlagBits stage)
    : m_stage(stage)
  {
    createShaderModule(logicalDevice, filename);
  }

  vk::PipelineShaderStageCreateInfo ShaderModule::getShaderStageCreateInfo() const
  {
    const vk::PipelineShaderStageCreateInfo shaderStageCreateInfo {
      .stage = m_stage,
      .module = *m_module,
      .pName = "main"
    };

    return shaderStageCreateInfo;
  }

  std::vector<char> ShaderModule::readFile(const char* filename)
  {
    std::ifstream file(filename, std::ios::ate | std::ios::binary);

    if (!file.is_open())
    {
      throw std::runtime_error("failed to open file!");
    }

    const size_t fileSize = file.tellg();
    std::vector<char> buffer(fileSize);

    file.seekg(0);
    file.read(buffer.data(), static_cast<std::streamsize>(fileSize));

    file.close();

    return buffer;
  }

  void ShaderModule::createShaderModule(const std::shared_ptr<LogicalDevice>& logicalDevice,
                                        const char* file)
  {
    const auto code = readFile(file);

    const vk::ShaderModuleCreateInfo shaderModuleCreateInfo {
      .codeSize = code.size(),
      .pCode = reinterpret_cast<const uint32_t*>(code.data())
    };

    m_module = logicalDevice->createShaderModule(shaderModuleCreateInfo);
  }

} // namespace vke