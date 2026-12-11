#pragma once

#include <cstdint>
#include <utility>

namespace vmsound::audio::detail {

// A condition-variable wait can return without the predicate becoming true
// (timeout, spurious wake-up or a notification racing a lock-free publisher).
// Always re-evaluate the predicate before sleeping again.
template <typename Predicate, typename Wait>
void wait_for_wasapi_completion(Predicate&& predicate, Wait&& wait) {
    while (!predicate()) wait();
}

// Initialization and startup waits must both observe the lock-free
// emergency failure signal. If the worker cannot acquire the state mutex to
// publish initialization_completed, the atomic flag is its only wake-up state.
[[nodiscard]] constexpr bool wasapi_initialization_wait_completed(
    bool initialization_completed,
    bool worker_failed) noexcept {
    return initialization_completed || worker_failed;
}

// The worker can fail before publishing a diagnostic (for example, if
// allocating the diagnostic itself fails). The control thread must still
// stop waiting once the lock-free failure signal has been published.
[[nodiscard]] constexpr bool wasapi_start_wait_completed(
    bool start_completed,
    bool diagnostic_available,
    bool worker_failed) noexcept {
    return start_completed || diagnostic_available || worker_failed;
}

// The worker waiting for start must also observe a stop request that was
// published atomically. Its timed wait closes the notification-to-sleep race.
[[nodiscard]] constexpr bool wasapi_start_request_wait_completed(
    bool start_requested,
    bool stop_requested) noexcept {
    return start_requested || stop_requested;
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

// Keep the first typed failure category even when later cleanup operations
// fail. This is separate from the worker-health flag because initialization
// failures are diagnosed before asynchronous rendering begins.
template <typename AtomicFailureKind, typename FailureKind>
[[nodiscard]] bool publish_wasapi_failure_kind_once(
    AtomicFailureKind& published,
    FailureKind kind) noexcept {
    auto expected = FailureKind::None;
    return published.compare_exchange_strong(
        expected,
        kind,
        std::memory_order_acq_rel,
        std::memory_order_acquire);
}

// Run a cleanup operation and contain exceptions from both the operation
// and its diagnostic callback. Cleanup code is used from noexcept worker exits.
template <typename Cleanup, typename OnFailure>
[[nodiscard]] bool run_wasapi_cleanup_noexcept(
    Cleanup&& cleanup,
    OnFailure&& on_failure) noexcept {
    bool succeeded = false;
    try {
        succeeded = std::forward<Cleanup>(cleanup)();
    } catch (...) {
        succeeded = false;
    }
    if (succeeded) return true;

    try {
        std::forward<OnFailure>(on_failure)();
    } catch (...) {
        // Failure reporting must never terminate worker cleanup.
    }
    return false;
}

enum class WasapiWaitOutcome {
    StopSignaled,
    RenderSignaled,
    Timeout,
    Failed,
    Unexpected
};

[[nodiscard]] constexpr WasapiWaitOutcome classify_wasapi_wait_result(
    std::uint32_t wait_result,
    std::uint32_t stop_object,
    std::uint32_t render_object,
    std::uint32_t timeout_result,
    std::uint32_t failed_result) noexcept {
    if (wait_result == stop_object) return WasapiWaitOutcome::StopSignaled;
    if (wait_result == render_object) return WasapiWaitOutcome::RenderSignaled;
    if (wait_result == timeout_result) return WasapiWaitOutcome::Timeout;
    if (wait_result == failed_result) return WasapiWaitOutcome::Failed;
    return WasapiWaitOutcome::Unexpected;
}

[[nodiscard]] constexpr bool wasapi_should_stop_render_worker(
    bool stop_event_signaled,
    bool stop_requested) noexcept {
    return stop_event_signaled || stop_requested;
}

} // namespace vmsound::audio::detail
