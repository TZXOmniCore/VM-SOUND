#pragma once

#include "core/events.hpp"

#include <cstdint>
#include <functional>
#include <mutex>
#include <unordered_map>

namespace vmsound::core {

// Control-plane only. publish() may lock, copy callbacks and allocate;
// never call it from a real-time audio callback.
class EventBus final {
public:
    using SubscriptionId = std::uint64_t;
    using Handler = std::function<void(const AppEvent&)>;

    [[nodiscard]] SubscriptionId subscribe(Handler handler);
    void unsubscribe(SubscriptionId id);
    void publish(const AppEvent& event) const;

private:
    mutable std::mutex mutex_;
    std::unordered_map<SubscriptionId, Handler> handlers_;
    SubscriptionId next_id_{1};
};

} // namespace vmsound::core
