#include "core/event_bus.hpp"
#include <exception>
#include <string>
#include <vector>

namespace vmsound::core {
EventBus::SubscriptionId EventBus::subscribe(Handler handler) {
    if (!handler) return 0;
    std::scoped_lock lock(mutex_);
    const auto id = next_id_++;
    handlers_.emplace(id, std::move(handler));
    return id;
}
void EventBus::unsubscribe(SubscriptionId id) {
    std::scoped_lock lock(mutex_);
    handlers_.erase(id);
}
Result<void> EventBus::publish(const AppEvent& event) const {
    std::vector<Handler> snapshot;
    {
        std::scoped_lock lock(mutex_);
        snapshot.reserve(handlers_.size());
        for (const auto& [id, handler] : handlers_) {
            (void)id;
            snapshot.push_back(handler);
        }
    }
    bool failed = false;
    std::string first_error;
    for (const auto& handler : snapshot) {
        try {
            handler(event);
        } catch (const std::exception& exception) {
            if (!failed) { failed = true; first_error = exception.what(); }
        } catch (...) {
            if (!failed) { failed = true; first_error = "Event handler raised a non-standard exception."; }
        }
    }
    if (failed) {
        return Result<void>::failure(ErrorCode::Internal,
            "One or more event handlers failed. First error: " + first_error);
    }
    return Result<void>::success();
}
} // namespace vmsound::core
