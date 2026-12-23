#pragma once

#include <cstddef>
#include <functional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "order.hpp"

class EventManager {
public:
  // Callback type to receive EngineEvent.
  using EventCallback = std::function<void(const EngineEvent &)>;

  EventManager() = default;
  ~EventManager() = default;

  // Single-instance data flow: no copying.
  EventManager(const EventManager &) = delete;
  EventManager &operator=(const EventManager &) = delete;

  // Register a listener (e.g. a trade log or benchmark observer).
  void registerListener(EventCallback listener) {
    if (!listener) {
      throw std::invalid_argument("Cannot register an empty listener");
    }
    listeners_.push_back(std::move(listener));
  }

  // Broadcast an event to all registered listeners.
  void publish(const EngineEvent &event) const {
    for (const auto &listener : listeners_) {
      listener(event);
    }
  }

  std::size_t listenerCount() const { return listeners_.size(); }

private:
  std::vector<EventCallback> listeners_;
};
