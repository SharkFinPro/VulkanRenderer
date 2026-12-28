#include "PooledMemory.h"
#include "DeviceMemoryAllocator.h"
#include <cstddef>
#include <utility>

namespace vke {

  PooledMemory::PooledMemory(DeviceMemoryAllocator& allocator,
                             DeviceMemoryBlock& block,
                             const vk::DeviceSize offset,
                             const vk::DeviceSize size)
    : m_allocator(&allocator),
      m_block(&block),
      m_offset(offset),
      m_size(size)
  {
  }

  PooledMemory::PooledMemory(PooledMemory&& other) noexcept
    : m_allocator(std::exchange(other.m_allocator, nullptr)),
      m_block(std::exchange(other.m_block, nullptr)),
      m_offset(std::exchange(other.m_offset, 0)),
      m_size(std::exchange(other.m_size, 0))
  {
  }

  PooledMemory& PooledMemory::operator=(PooledMemory&& other) noexcept
  {
    if (this != &other)
    {
      clear();

      m_allocator = std::exchange(other.m_allocator, nullptr);
      m_block = std::exchange(other.m_block, nullptr);
      m_offset = std::exchange(other.m_offset, 0);
      m_size = std::exchange(other.m_size, 0);
    }

    return *this;
  }

  PooledMemory::~PooledMemory()
  {
    clear();
  }

  const vk::raii::DeviceMemory& PooledMemory::get() const
  {
    return m_block->memory;
  }

  vk::DeviceSize PooledMemory::getOffset() const
  {
    return m_offset;
  }

  vk::DeviceSize PooledMemory::getSize() const
  {
    return m_size;
  }

  void* PooledMemory::map()
  {
    return static_cast<std::byte*>(m_allocator->map(*m_block)) + m_offset;
  }

  void PooledMemory::clear()
  {
    if (m_allocator)
    {
      m_allocator->free(*m_block, m_offset);
    }

    m_allocator = nullptr;
    m_block = nullptr;
    m_offset = 0;
    m_size = 0;
  }

} // namespace vke
