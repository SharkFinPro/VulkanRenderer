#ifndef VKE_FONTSELECTION_H
#define VKE_FONTSELECTION_H

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace vke {

  // The font, name and size Renderer2D draws text with. A lookup is called as lookup(name, size), returns a
  // std::shared_ptr<FontType> and throws for a font it cannot provide. A call that throws changes nothing.
  template<typename FontType>
  class FontSelection {
  public:
    template<typename Lookup>
    void select(const std::string& name, const uint32_t size, Lookup&& lookup)
    {
      requireSize(size);

      // Reserved first, so that nothing after the lookup can throw
      m_name.reserve(name.size());
      m_font = lookup(name, size);
      m_name = name;
      m_size = size;
    }

    // With no font chosen yet there is nothing to look up: the size applies when one is.
    template<typename Lookup>
    void resize(const uint32_t size, Lookup&& lookup)
    {
      requireSize(size);

      if (m_font)
      {
        m_font = lookup(m_name, size);
      }

      m_size = size;
    }

    [[nodiscard]] const std::shared_ptr<FontType>& require(const char* caller) const
    {
      if (!m_font)
      {
        throw std::logic_error(std::string(caller) + ": no font is selected, call textFont first");
      }

      return m_font;
    }

    [[nodiscard]] const std::string& name() const { return m_name; }

    [[nodiscard]] uint32_t size() const { return m_size; }

  private:
    std::shared_ptr<FontType> m_font;

    std::string m_name;

    uint32_t m_size = 12;

    static void requireSize(const uint32_t size)
    {
      if (size == 0)
      {
        throw std::invalid_argument("Renderer2D: the text size must be at least 1");
      }
    }
  };

} // vke

#endif //VKE_FONTSELECTION_H
