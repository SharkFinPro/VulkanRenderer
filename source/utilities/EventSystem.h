#ifndef VULKANPROJECT_EVENTSYSTEM_H
#define VULKANPROJECT_EVENTSYSTEM_H

#include "RequireArgument.h"
#include <algorithm>
#include <functional>
#include <memory>
#include <tuple>
#include <vector>

namespace vke {

  template<typename EventType>
  struct EventListener {
    std::shared_ptr<std::function<void(const EventType&)>> pCallback = nullptr;
  };

  template<typename... EventTypes>
  class EventSystem {
  public:
    // Throws std::invalid_argument on a null or empty callback, which emit() could not call.
    template<typename EventType, typename Callback>
    [[nodiscard]] EventListener<EventType> on(Callback&& callback)
    {
      auto& listeners = getListeners<EventType>();
      const auto pCallback = std::make_shared<std::function<void(const EventType&)>>(std::forward<Callback>(callback));
      requireArgument(*pCallback, "EventSystem::on", "callback");

      listeners.push_back(pCallback);

      return {
        pCallback
      };
    }

    template<typename EventType>
    void emit(const EventType& event) const
    {
      // Listeners may add or remove listeners, including themselves, while being called. Iterating a snapshot survives
      // additions and keeps a running callback alive; the membership check skips one removed earlier in this emission.
      const auto& listeners = getListeners<EventType>();
      const auto snapshot = listeners;

      for (const auto& pCallback : snapshot)
      {
        if (pCallback && std::ranges::find(listeners, pCallback) != listeners.end())
        {
          (*pCallback)(event);
        }
      }
    }

    template<typename EventType>
    void removeListener(EventListener<EventType>& listener)
    {
      std::erase_if(getListeners<EventType>(), [&](auto& cb) { return cb == listener.pCallback; });

      listener.pCallback.reset();
    }

  protected:
    EventSystem() = default;

  private:
    template<typename EventType>
    using ListenerVector = std::vector<std::shared_ptr<std::function<void(const EventType&)>>>;

    std::tuple<ListenerVector<EventTypes>...> m_listeners;

    template<typename EventType>
    auto& getListeners()
    {
      return std::get<ListenerVector<EventType>>(m_listeners);
    }

    template<typename EventType>
    const auto& getListeners() const
    {
      return std::get<ListenerVector<EventType>>(m_listeners);
    }
  };

} // vke

#endif //VULKANPROJECT_EVENTSYSTEM_H