#ifndef VKE_UPLOADSCHEDULE_H
#define VKE_UPLOADSCHEDULE_H

#include "TexelBlock.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <utility>
#include <vector>

namespace vke {

  // The least worth a part of its own of an upload made in parts, and what goes in a frame whose budget is below it
  inline constexpr uint64_t s_minUploadPart = 64 * 1024;

  // How many bytes of an upload made in parts to push now, with remainingBytes of it left: what the budget has room for
  // beside the pending bytes, so that no frame gets more than the budget. 0 to wait for a later frame.
  [[nodiscard]] constexpr uint64_t nextUploadPart(const uint64_t remainingBytes,
                                                  const uint64_t pendingBytes,
                                                  const uint64_t budgetBytes)
  {
    const uint64_t least = std::min(remainingBytes, s_minUploadPart);
    // Alone, a part goes whatever the budget, or it would wait for ever
    const uint64_t room = pendingBytes == 0 ? std::max(budgetBytes, least)
                                            : budgetBytes - std::min(pendingBytes, budgetBytes);

    return room < least ? 0 : std::min(remainingBytes, room);
  }

  // Whole rows of one mip level, in texels. In a compressed format they begin where a row of blocks does, and end where
  // one does or with the level.
  struct MipRows {
    uint32_t level = 0;
    uint32_t firstRow = 0;
    uint32_t rowCount = 0;
    uint32_t width = 0;
    // Where they start in the part, and how much of it they take
    uint64_t offset = 0;
    uint64_t bytes = 0;
    // Where they start in the level
    uint64_t levelOffset = 0;
  };

  // The rows of an image's finest mip levels in the order they are uploaded: from the coarsest of them to level 0, each
  // from its first row on, in parts of the size nextUploadPart allows. A level larger than a part is split between rows, of
  // blocks in a compressed format.
  class MipUploadCursor {
  public:
    constexpr MipUploadCursor() = default;

    // width and height are level 0's, and levelCount how many levels to upload, from that one on
    constexpr MipUploadCursor(const uint32_t width,
                              const uint32_t height,
                              const uint32_t levelCount,
                              const TexelBlock block)
      : m_width(width),
        m_height(height),
        m_levelsLeft(levelCount),
        m_block(block)
    {
      for (uint32_t level = 0; level < levelCount; ++level)
      {
        m_remainingBytes += rowBytes(level) * m_block.count(extent(m_height, level));
      }
    }

    [[nodiscard]] constexpr uint64_t remainingBytes() const
    {
      return m_remainingBytes;
    }

    // Moves past the next part, calling onRows(const MipRows&) for each level in it, and returns its bytes. 0 allowed
    // bytes take nothing.
    template <typename F>
    constexpr uint64_t take(const uint64_t allowedBytes,
                            F&& onRows)
    {
      uint64_t taken = 0;

      while (m_levelsLeft > 0 && allowedBytes > 0)
      {
        const uint32_t level = m_levelsLeft - 1;
        const uint32_t height = extent(m_height, level);
        const uint32_t rowsLeft = m_block.count(height) - m_row;
        const uint64_t fitting = (allowedBytes - std::min(taken, allowedBytes)) / rowBytes(level);
        // A row larger than what is allowed goes alone, or it would wait for ever
        const uint64_t rows = std::min<uint64_t>(rowsLeft, taken == 0 ? std::max<uint64_t>(fitting, 1) : fitting);

        if (rows == 0)
        {
          break;
        }

        const uint64_t bytes = rows * rowBytes(level);
        const uint32_t firstRow = m_row * m_block.extent;

        onRows(MipRows {
          .level = level,
          .firstRow = firstRow,
          .rowCount = std::min(static_cast<uint32_t>(rows) * m_block.extent, height - firstRow),
          .width = extent(m_width, level),
          .offset = taken,
          .bytes = bytes,
          .levelOffset = m_row * rowBytes(level)
        });

        taken += bytes;
        m_remainingBytes -= bytes;
        m_row += static_cast<uint32_t>(rows);

        if (rows == rowsLeft)
        {
          m_row = 0;
          --m_levelsLeft;
        }
      }

      return taken;
    }

    // What the next part holds at most given how many bytes are allowed: whole rows, and at least one
    [[nodiscard]] constexpr uint64_t nextPartBytes(const uint64_t allowedBytes) const
    {
      MipUploadCursor ahead = *this;

      return ahead.take(allowedBytes, [](const MipRows&) {});
    }

  private:
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    uint32_t m_levelsLeft = 0;
    TexelBlock m_block;
    // Of blocks
    uint32_t m_row = 0;
    uint64_t m_remainingBytes = 0;

    [[nodiscard]] static constexpr uint32_t extent(const uint32_t size,
                                                   const uint32_t level)
    {
      return std::max(size >> level, 1u);
    }

    [[nodiscard]] constexpr uint64_t rowBytes(const uint32_t level) const
    {
      return static_cast<uint64_t>(m_block.count(extent(m_width, level))) * m_block.bytes;
    }
  };

  // A FIFO of pending uploads with a per-frame byte budget. Engine-independent so the scheduling rules are unit tested
  // without a GPU.
  template <typename T>
  class UploadSchedule {
  public:
    // Appends at the back; the oldest item is taken first.
    void push(T item,
              const uint64_t bytes)
    {
      m_items.push_back(Entry { std::move(item), bytes });
      m_pendingBytes += bytes;
    }

    // Pops, oldest first, items while their running total stays within budgetBytes, calling onTake(T&&) for each, and
    // returns the bytes taken. It stops at the first item that does not fit and never skips ahead, so order is kept.
    // An oversized head is taken alone, and only when nothing was taken yet in this call, so it never waits forever.
    // A budget of 0 therefore takes one non-empty item per call.
    template <typename F>
    uint64_t take(const uint64_t budgetBytes,
                  F&& onTake)
    {
      uint64_t taken = 0;
      bool any = false;

      while (!m_items.empty())
      {
        const uint64_t bytes = m_items.front().bytes;
        const bool fits = taken <= budgetBytes && bytes <= budgetBytes - taken;

        if (!fits && any)
        {
          break;
        }

        T item = std::move(m_items.front().item);
        m_items.pop_front();

        any = true;
        taken += bytes;
        m_pendingBytes -= bytes;

        onTake(std::move(item));

        if (!fits)
        {
          break;
        }
      }

      return taken;
    }

    // What a frame is to record: items taken as take does, which stay pending until confirmBatch. Without it, as when
    // the frame was abandoned before it was submitted, the next call hands out the same ones and takes no others.
    [[nodiscard]] std::span<T> takeBatch(const uint64_t budgetBytes)
    {
      if (m_batch.empty())
      {
        m_batchBytes = take(budgetBytes, [this](T&& item) { m_batch.push_back(std::move(item)); });
      }

      return m_batch;
    }

    // Once the batch was submitted: calls onDone(T&) for each of its items, in order, and lets go of them. Does nothing
    // without a batch.
    template <typename F>
    void confirmBatch(F&& onDone)
    {
      for (T& item : m_batch)
      {
        onDone(item);
      }

      // Keeps its capacity
      m_batch.clear();
      m_batchBytes = 0;
    }

    // The batch counts as pending in these three
    [[nodiscard]] bool empty() const
    {
      return m_items.empty() && m_batch.empty();
    }

    [[nodiscard]] size_t size() const
    {
      return m_items.size() + m_batch.size();
    }

    [[nodiscard]] uint64_t pendingBytes() const
    {
      return m_pendingBytes + m_batchBytes;
    }

    // Drops everything without taking it.
    void clear()
    {
      m_items.clear();
      m_batch.clear();
      m_pendingBytes = 0;
      m_batchBytes = 0;
    }

  private:
    struct Entry {
      T item;
      uint64_t bytes;
    };

    std::deque<Entry> m_items;
    std::vector<T> m_batch;

    // Of m_items, and of m_batch
    uint64_t m_pendingBytes = 0;
    uint64_t m_batchBytes = 0;
  };

} // namespace vke

#endif //VKE_UPLOADSCHEDULE_H
