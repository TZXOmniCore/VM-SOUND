#include "core/event_bus.hpp"

#include <vector>

namespace vmsound::core {

EventBus::SubscriptionId EventBus::subscribe(Handler handler) {
    if (!handler) {
        return 0;
    }
    std::scoped_lock lock(mutex_);
    const auto id = next_id_++;
    handlers_.emplace(id, std::move(handler));
    return id;
}

void EventBus::unsubscribe(SubscriptionId id) {
    std::scoped_lock lock(mutex_);
    handlers_.erase(id);
}

void EventBus::publish(const AppEvent& event) const {
    std::vector<Handler> snapshot;
    {
        std::scoped_lock lock(mutex_);
        snapshot.reserve(handlers_.size());
        for (const auto& [id, handler] : handlers_) {
            (void)id;
            snapshot.push_back(handler);
        }
    }

    // Snapshot semantics: a handler already copied here may complete after unsubscribe().
    for (const auto& handler : snapshot) {
        handler(event);
    }
}

} // namespace vmsound::core
