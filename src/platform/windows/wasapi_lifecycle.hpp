#pragma once

#include <utility>

namespace vmsound::audio::detail {

// The worker can fail before publishing a diagnostic (for example, if
// allocating the diagnostic itself fails). The control thread must still
// stop waiting once the lock-free failure signal has been published.
[[nodiscard]] constexpr bool wasapi_start_wait_completed(
    bool start_completed,
    bool diagnostic_available,
    bool worker_failed) noexcept {
    return start_completed || diagnostic_available || worker_failed;
}

// Record a successful Start() before publishing its result to another thread.
// If publishing throws, worker cleanup must still know that Stop() is required.
template <typename Publish>
[[nodiscard]] bool record_wasapi_start_result(
    bool start_succeeded,
    bool& client_started,
    Publish&& publish) {
    if (start_succeeded) client_started = true;
    std::forward<Publish>(publish)();
    return start_succeeded;
}

// Only the first published worker failure may set the diagnostic/category.
// The failure signal is authoritative even when emergency publication could
// not preserve a textual diagnostic.
template <typename Record>
[[nodiscard]] bool record_wasapi_failure_once(
    bool failure_already_published,
    Record&& record) {
    if (failure_already_published) return false;
    std::forward<Record>(record)();
    return true;
}

[[nodiscard]] constexpr bool wasapi_should_stop_render_worker(
    bool stop_event_signaled,
    bool stop_requested) noexcept {
    return stop_event_signaled || stop_requested;
}

} // namespace vmsound::audio::detail
