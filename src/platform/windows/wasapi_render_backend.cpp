#ifdef _WIN32

#include "platform/windows/wasapi_render_backend.hpp"
#include "platform/windows/wasapi_failure_classification.hpp"
#include "platform/windows/wasapi_lifecycle.hpp"
#include "platform/windows/wasapi_format.hpp"
#include "platform/windows/wasapi_buffer_lifecycle.hpp"
#include "platform/windows/wasapi_endpoint_notifications.hpp"
#include "audio/pcm_conversion.hpp"

#include <Windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <iomanip>
#include <memory>
#include <mutex>
#include <new>
#include <sstream>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace vmsound::audio {
namespace {
using Microsoft::WRL::ComPtr;
using core::ErrorCode;
using core::Result;

[[nodiscard]] std::string describe_hresult(const char* operation, HRESULT result) {
    std::ostringstream stream;
    stream << operation << " failed (HRESULT=0x" << std::hex << std::uppercase
           << static_cast<unsigned long>(result) << ").";
    return stream.str();
}

struct ComApartment final {
    HRESULT result{CoInitializeEx(nullptr, COINIT_MULTITHREADED)};
    bool must_uninitialize{SUCCEEDED(result)};
    [[nodiscard]] bool usable() const noexcept {
        return SUCCEEDED(result) || result == RPC_E_CHANGED_MODE;
    }
    ~ComApartment() { if (must_uninitialize) CoUninitialize(); }
};

struct TaskMemDeleter {
    void operator()(WAVEFORMATEX* value) const noexcept { CoTaskMemFree(value); }
};

struct TaskMemStringDeleter {
    void operator()(wchar_t* value) const noexcept { CoTaskMemFree(value); }
};

struct ScopedPropVariant final {
    ScopedPropVariant() noexcept { PropVariantInit(&value); }
    ~ScopedPropVariant() { PropVariantClear(&value); }

    ScopedPropVariant(const ScopedPropVariant&) = delete;
    ScopedPropVariant& operator=(const ScopedPropVariant&) = delete;

    PROPVARIANT value{};
};

[[nodiscard]] std::size_t wave_format_size(const WAVEFORMATEX* format) noexcept {
    return format == nullptr ? 0U : sizeof(WAVEFORMATEX) + static_cast<std::size_t>(format->cbSize);
}

[[nodiscard]] std::wstring device_friendly_name(IMMDevice* device, const std::wstring& fallback) {
    if (device == nullptr) return fallback;

    ComPtr<IPropertyStore> properties;
    const HRESULT open_result = device->OpenPropertyStore(STGM_READ, &properties);
    if (FAILED(open_result) || !properties) return fallback;

    ScopedPropVariant value;
    std::wstring name = fallback;
    if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &value.value)) &&
        value.value.vt == VT_LPWSTR && value.value.pwszVal != nullptr) {
        name = value.value.pwszVal;
    }
    return name;
}

[[nodiscard]] std::wstring default_render_device_id(IMMDeviceEnumerator* enumerator) {
    ComPtr<IMMDevice> device;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device) return {};
    LPWSTR raw_id = nullptr;
    const HRESULT id_result = device->GetId(&raw_id);
    std::unique_ptr<wchar_t, TaskMemStringDeleter> owned_id(raw_id);
    if (FAILED(id_result) || !owned_id) return {};
    return std::wstring(owned_id.get());
}

class WasapiEndpointNotificationClient final : public IMMNotificationClient {
public:
    WasapiEndpointNotificationClient(
        std::wstring active_endpoint_id,
        bool follows_default_endpoint,
        std::atomic_bool& device_change_pending)
        : active_endpoint_id_(std::move(active_endpoint_id)),
          follows_default_endpoint_(follows_default_endpoint),
          device_change_pending_(device_change_pending) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID interface_id, void** object) override {
        if (object == nullptr) return E_POINTER;
        *object = nullptr;
        if (IsEqualIID(interface_id, __uuidof(IUnknown)) ||
            IsEqualIID(interface_id, __uuidof(IMMNotificationClient))) {
            *object = static_cast<IMMNotificationClient*>(this);
            (void)AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return references_.fetch_add(1U, std::memory_order_relaxed) + 1U;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = references_.fetch_sub(1U, std::memory_order_acq_rel) - 1U;
        if (remaining == 0U) delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(
        EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eConsole) {
            signal_if_relevant(
                detail::WasapiEndpointNotificationKind::DefaultRenderConsoleChanged, false);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR device_id) override {
        signal_if_relevant(
            detail::WasapiEndpointNotificationKind::ActiveEndpointRemoved,
            matches_active_endpoint(device_id));
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR device_id, DWORD new_state) override {
        if ((new_state & DEVICE_STATE_ACTIVE) == 0U) {
            signal_if_relevant(
                detail::WasapiEndpointNotificationKind::ActiveEndpointUnavailable,
                matches_active_endpoint(device_id));
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override {
        return S_OK;
    }

private:
    [[nodiscard]] bool matches_active_endpoint(LPCWSTR device_id) const noexcept {
        return device_id != nullptr &&
            detail::wasapi_endpoint_id_matches(
                active_endpoint_id_, std::wstring_view(device_id));
    }

    void signal_if_relevant(
        detail::WasapiEndpointNotificationKind kind,
        bool active_endpoint_matches) noexcept {
        if (detail::wasapi_endpoint_notification_affects_stream(
                kind, follows_default_endpoint_, active_endpoint_matches)) {
            // MMNotificationClient callbacks must not block, take locks, or
            // release MMDevice objects. Publish only this lock-free signal.
            device_change_pending_.store(true, std::memory_order_release);
        }
    }

    std::atomic<ULONG> references_{1U};
    const std::wstring active_endpoint_id_;
    const bool follows_default_endpoint_;
    std::atomic_bool& device_change_pending_;
};

} // namespace

struct WasapiRenderBackend::Impl final {
    explicit Impl(std::wstring id) : endpoint_id(std::move(id)) {}

    std::wstring endpoint_id;
    AudioDeviceConfig requested{};
    AudioDeviceConfig actual{};
    AudioCallback callback{nullptr};
    void* callback_user_data{nullptr};

    std::mutex mutex;
    std::condition_variable condition;
    std::thread worker;

    bool initialization_completed{false};
    bool initialization_succeeded{false};
    std::string initialization_error;
    bool start_requested{false};
    bool start_completed{false};
    bool start_succeeded{false};
    std::string start_error;
    std::atomic_bool stop_requested{false};
    std::string runtime_error;
    std::atomic_bool runtime_failed{false};
    std::atomic<AudioBackendFailureKind> runtime_failure{AudioBackendFailureKind::None};
    std::atomic_bool device_change_pending{false};

    HANDLE render_event{nullptr};
    HANDLE stop_event{nullptr};

    struct WorkerResources final {
        // Declared before the enumerator so the notifier outlives its source
        // during reverse-order COM resource destruction.
        ComPtr<IMMNotificationClient> notification_client;
        ComPtr<IMMDeviceEnumerator> enumerator;
        ComPtr<IMMDevice> device;
        ComPtr<IAudioClient> audio_client;
        ComPtr<IAudioRenderClient> render_client;
        HANDLE local_render_event{nullptr};
        HANDLE local_stop_event{nullptr};
        HANDLE mmcss_handle{nullptr};
        bool client_started{false};
        bool notifications_registered{false};
        std::wstring active_endpoint_id;
        std::vector<std::byte> selected_format_storage;
        std::vector<float> planar_storage;
        std::vector<float*> output_channel_pointers;
        std::vector<const float*> output_channel_views;
        PcmSampleFormat pcm_format{};
        UINT32 buffer_frames{0U};
        UINT32 channel_count{0U};

        [[nodiscard]] const WAVEFORMATEX* active_format() const noexcept {
            return reinterpret_cast<const WAVEFORMATEX*>(selected_format_storage.data());
        }
    };

    [[nodiscard]] Result<void> initialize_backend(
        const AudioDeviceConfig& config, AudioCallback audio_callback, void* user_data) {
        if (!config.is_valid()) {
            return Result<void>::failure(ErrorCode::InvalidArgument, "Invalid WASAPI configuration.");
        }
        if (config.input_channels != 0U) {
            return Result<void>::failure(
                ErrorCode::InvalidArgument,
                "The initial WASAPI renderer is output-only; set input_channels to zero.");
        }
        if (config.sample_rate != static_cast<double>(static_cast<std::uint32_t>(config.sample_rate))) {
            return Result<void>::failure(ErrorCode::InvalidArgument, "WASAPI sample rate must be an integer value.");
        }

        {
            std::scoped_lock lock(mutex);
            if (worker.joinable()) {
                return Result<void>::failure(ErrorCode::InvalidState, "WASAPI backend is already initialized.");
            }
            requested = config;
            actual = config;
            callback = audio_callback;
            callback_user_data = user_data;
            initialization_completed = false;
            initialization_succeeded = false;
            initialization_error.clear();
            start_requested = false;
            start_completed = false;
            start_succeeded = false;
            start_error.clear();
            stop_requested.store(false, std::memory_order_release);
            runtime_error.clear();
            runtime_failure.store(AudioBackendFailureKind::None, std::memory_order_release);
            runtime_failed.store(false, std::memory_order_release);
            device_change_pending.store(false, std::memory_order_release);
            render_event = nullptr;
            stop_event = nullptr;
        }

        try {
            worker = std::thread([this] { run_worker(); });
        } catch (const std::exception& exception) {
            return Result<void>::failure(
                ErrorCode::Backend,
                std::string("Unable to create WASAPI worker thread: ") + exception.what());
        }

        std::string initialization_message;
        bool initialization_ok = false;
        {
            std::unique_lock lock(mutex);
            // The emergency publisher may have to set runtime_failed
            // without acquiring mutex. A notify_all() from that lock-free
            // fallback can race between predicate evaluation and the actual
            // condition-variable sleep. Timed rechecks close that lost-wakeup
            // window without adding work to the render callback.
            detail::wait_for_wasapi_completion(
                [this] {
                    return detail::wasapi_initialization_wait_completed(
                        initialization_completed,
                        runtime_failed.load(std::memory_order_acquire));
                },
                [this, &lock] {
                    (void)condition.wait_for(lock, std::chrono::milliseconds(100));
                });
            initialization_ok = initialization_completed && initialization_succeeded;
            initialization_message = initialization_error;
        }
        if (!initialization_ok) {
            if (worker.joinable()) worker.join();
            if (initialization_message.empty()) {
                initialization_message = runtime_failed.load(std::memory_order_acquire)
                    ? "WASAPI worker failed during initialization before preserving its diagnostic."
                    : "WASAPI worker did not complete initialization.";
            }
            return Result<void>::failure(ErrorCode::Backend, initialization_message);
        }
        return Result<void>::success();
    }

    [[nodiscard]] Result<void> start_backend() {
        std::unique_lock lock(mutex);
        if (!worker.joinable() || !initialization_completed || !initialization_succeeded) {
            return Result<void>::failure(ErrorCode::InvalidState, "WASAPI backend is not initialized.");
        }
        if (start_requested || start_completed) {
            return Result<void>::failure(ErrorCode::InvalidState, "WASAPI backend has already been started.");
        }
        if (device_change_pending.load(std::memory_order_acquire)) {
            return Result<void>::failure(
                ErrorCode::Backend,
                "The WASAPI endpoint changed during initialization; initialize the backend again before starting.");
        }
        start_requested = true;
        condition.notify_all();
        // The lock-free emergency failure publisher can notify without
        // owning mutex. Recheck periodically so a notification racing with
        // condition_variable::wait cannot leave the control thread asleep.
        detail::wait_for_wasapi_completion(
            [this] {
                return detail::wasapi_start_wait_completed(
                    start_completed,
                    !runtime_error.empty(),
                    runtime_failed.load(std::memory_order_acquire));
            },
            [this, &lock] {
                (void)condition.wait_for(lock, std::chrono::milliseconds(100));
            });
        // A render failure can race with the wake-up after IAudioClient::Start
        // succeeds. If it is already recorded when this control thread resumes,
        // do not report a successful start for a worker that has already exited.
        if (!runtime_error.empty()) {
            return Result<void>::failure(ErrorCode::Backend, runtime_error);
        }
        if (runtime_failed.load(std::memory_order_acquire)) {
            return Result<void>::failure(
                ErrorCode::Backend,
                "WASAPI worker failed during startup before preserving its diagnostic.");
        }
        if (!start_succeeded) {
            const auto message = start_error.empty()
                ? "WASAPI worker did not complete stream startup."
                : start_error;
            return Result<void>::failure(ErrorCode::Backend, message);
        }
        if (device_change_pending.load(std::memory_order_acquire)) {
            return Result<void>::failure(
                ErrorCode::Backend,
                "The WASAPI endpoint changed during stream startup; initialize the backend again.");
        }
        return Result<void>::success();
    }

    void request_stop_noexcept() noexcept {
        // Publish cancellation before taking mutex. If lock acquisition fails,
        // the worker still observes this atomic state through its timed wait or
        // the render loop's bounded event wait.
        stop_requested.store(true, std::memory_order_release);
        condition.notify_all();
    }

    void publish_failure_kind_once(AudioBackendFailureKind kind) noexcept {
        (void)detail::publish_wasapi_failure_kind_once(runtime_failure, kind);
    }

    [[nodiscard]] Result<void> stop_backend() {
        request_stop_noexcept();
        {
            std::scoped_lock lock(mutex);
            // The worker clears/closes this handle under this same mutex.
            // A bounded wait in render_loop() is the fallback if SetEvent fails.
            if (worker.joinable() && stop_event != nullptr && !SetEvent(stop_event)) {
                const DWORD signal_error = GetLastError();
                try {
                    (void)detail::record_wasapi_failure_once(
                        runtime_failed.load(std::memory_order_acquire),
                        [&] {
                            runtime_error = "SetEvent(WASAPI stop event) failed. Win32 error: " +
                                std::to_string(signal_error);
                            publish_failure_kind_once(AudioBackendFailureKind::Other);
                        });
                } catch (...) {
                    auto expected = AudioBackendFailureKind::None;
                    (void)runtime_failure.compare_exchange_strong(
                        expected,
                        AudioBackendFailureKind::Other,
                        std::memory_order_acq_rel,
                        std::memory_order_acquire);
                }
                runtime_failed.store(true, std::memory_order_release);
            }
        }
        if (worker.joinable() && worker.get_id() != std::this_thread::get_id()) worker.join();

        std::scoped_lock lock(mutex);
        if (!runtime_error.empty()) return Result<void>::failure(ErrorCode::Backend, runtime_error);
        if (runtime_failed.load(std::memory_order_acquire)) {
            return Result<void>::failure(
                ErrorCode::Backend,
                "WASAPI worker failed, but its diagnostic could not be preserved.");
        }
        return Result<void>::success();
    }

    void shutdown_backend() noexcept {
        request_stop_noexcept();
        try {
            (void)stop_backend();
        } catch (...) {
            // Destruction/shutdown must not allow mutex, result-allocation or
            // thread-join exceptions to escape this noexcept boundary. The
            // stop flag is already published, so make a final join attempt.
            if (worker.joinable() && worker.get_id() != std::this_thread::get_id()) {
                try {
                    worker.join();
                } catch (...) {
                    // There is no safe detach fallback: the worker uses Impl.
                    // Keep shutdown noexcept and leave join ownership intact.
                }
            }
        }
    }

    void report_initialization_failure(const std::string& message) {
        {
            std::scoped_lock lock(mutex);
            initialization_completed = true;
            initialization_succeeded = false;
            initialization_error = message;
        }
        condition.notify_all();
    }

    void report_initialization_failure(const std::string& message, HRESULT result) {
        {
            std::scoped_lock lock(mutex);
            initialization_completed = true;
            initialization_succeeded = false;
            initialization_error = message;
            // Preserve endpoint/service invalidation even when it occurs before
            // the render worker reaches its asynchronous running state. This
            // diagnostic is queried on the control thread after start() fails.
            publish_failure_kind_once(classify_wasapi_failure(result));
        }
        condition.notify_all();
    }

    void report_initialization_success(const AudioDeviceConfig& config) {
        {
            std::scoped_lock lock(mutex);
            actual = config;
            initialization_completed = true;
            initialization_succeeded = true;
        }
        condition.notify_all();
    }

    void report_start_result(HRESULT result) {
        {
            std::scoped_lock lock(mutex);
            start_succeeded = SUCCEEDED(result);
            if (FAILED(result)) {
                // Preserve the typed endpoint/service failure even though this
                // is still part of the synchronous start transaction.
                publish_failure_kind_once(classify_wasapi_failure(result));
                // Build the diagnostic before publishing completion. If
                // allocation throws, run_worker()'s exception path can still
                // publish the fallback failure and wake start_backend().
                start_error = describe_hresult("IAudioClient::Start", result);
            }
            start_completed = true;
        }
        condition.notify_all();
    }

    void report_start_rejection(const char* message) {
        {
            std::scoped_lock lock(mutex);
            start_succeeded = false;
            start_error = message;
            start_completed = true;
        }
        condition.notify_all();
    }

    void report_runtime_failure(
        const std::string& message,
        AudioBackendFailureKind kind = AudioBackendFailureKind::Other) {
        {
            std::scoped_lock lock(mutex);
            // runtime_failed is the authoritative first-failure marker.
            // Emergency publication can set it without allocating runtime_error;
            // a later cleanup HRESULT must not replace that original category.
            (void)detail::record_wasapi_failure_once(
                runtime_failed.load(std::memory_order_acquire),
                [&] {
                    runtime_error = message;
                    publish_failure_kind_once(kind);
                });
            runtime_failed.store(true, std::memory_order_release);
        }
        condition.notify_all();
    }

    void report_runtime_failure(const std::string& message, HRESULT result) {
        report_runtime_failure(message, classify_wasapi_failure(result));
    }

    void report_worker_exception(const std::string& message) {
        {
            std::scoped_lock lock(mutex);
            if (!initialization_completed) {
                initialization_completed = true;
                initialization_succeeded = false;
                initialization_error = message;
            } else {
                // Keep the same first-failure rule as HRESULT cleanup paths.
                // An emergency publisher may have preserved a typed category
                // without a message; a later worker exception must not replace it.
                (void)detail::record_wasapi_failure_once(
                    runtime_failed.load(std::memory_order_acquire),
                    [&] {
                        runtime_error = message;
                        publish_failure_kind_once(AudioBackendFailureKind::Other);
                    });
                // Publish the same lock-free health signal used by HRESULT failures.
                // AudioEngine::state() must expose exceptions from the worker too.
                runtime_failed.store(true, std::memory_order_release);
                // Wake start_backend() if the worker fails after initialization
                // but before it reports the result of IAudioClient::Start().
                if (start_requested && !start_completed) {
                    start_completed = true;
                    start_succeeded = false;
                    start_error = message;
                }
            }
        }
        condition.notify_all();
    }

    // Emergency path used when constructing or storing a diagnostic itself throws.
    // It deliberately publishes state without attempting another allocation.
    void publish_worker_failure_fallback() noexcept {
        try {
            {
                std::scoped_lock lock(mutex);
                if (!initialization_completed) {
                    initialization_completed = true;
                    initialization_succeeded = false;
                } else {
                    auto expected = AudioBackendFailureKind::None;
                    (void)runtime_failure.compare_exchange_strong(
                        expected,
                        AudioBackendFailureKind::Other,
                        std::memory_order_acq_rel,
                        std::memory_order_acquire);
                    runtime_failed.store(true, std::memory_order_release);
                    if (start_requested && !start_completed) {
                        start_completed = true;
                        start_succeeded = false;
                    }
                }
            }
        } catch (...) {
            // The atomic health signal is still useful if mutex acquisition fails.
            auto expected = AudioBackendFailureKind::None;
            (void)runtime_failure.compare_exchange_strong(
                expected,
                AudioBackendFailureKind::Other,
                std::memory_order_acq_rel,
                std::memory_order_acquire);
            runtime_failed.store(true, std::memory_order_release);
        }
        condition.notify_all();
    }

    void report_worker_exception_noexcept(const char* message) noexcept {
        try {
            report_worker_exception(std::string(message));
        } catch (...) {
            publish_worker_failure_fallback();
        }
    }

    void report_win32_cleanup_failure_noexcept(const char* operation, DWORD error) noexcept {
        try {
            report_runtime_failure(
                std::string(operation) + " failed. Win32 error: " + std::to_string(error));
        } catch (...) {
            publish_worker_failure_fallback();
        }
    }

    void close_worker_events(HANDLE local_render_event, HANDLE local_stop_event) noexcept {
        try {
            std::scoped_lock lock(mutex);
            if (render_event == local_render_event) render_event = nullptr;
            if (stop_event == local_stop_event) stop_event = nullptr;
        } catch (...) {
            // Handle closure must still proceed if mutex acquisition reports an error.
        }

        if (local_render_event != nullptr) {
            DWORD close_error = ERROR_GEN_FAILURE;
            (void)detail::run_wasapi_cleanup_noexcept(
                [&]() noexcept {
                    if (CloseHandle(local_render_event)) return true;
                    close_error = GetLastError();
                    return false;
                },
                [&]() noexcept {
                    report_win32_cleanup_failure_noexcept("CloseHandle(render event)", close_error);
                });
        }
        if (local_stop_event != nullptr) {
            DWORD close_error = ERROR_GEN_FAILURE;
            (void)detail::run_wasapi_cleanup_noexcept(
                [&]() noexcept {
                    if (CloseHandle(local_stop_event)) return true;
                    close_error = GetLastError();
                    return false;
                },
                [&]() noexcept {
                    report_win32_cleanup_failure_noexcept("CloseHandle(stop event)", close_error);
                });
        }
    }

    [[nodiscard]] bool render_one_buffer(const WorkerResources& resources) {
        UINT32 padding = 0U;
        HRESULT result = resources.audio_client->GetCurrentPadding(&padding);
        if (FAILED(result)) {
            report_runtime_failure(describe_hresult("IAudioClient::GetCurrentPadding", result), result);
            return false;
        }
        if (padding > resources.buffer_frames) {
            report_runtime_failure("WASAPI reported padding larger than the endpoint buffer.");
            return false;
        }

        const UINT32 frames_available = resources.buffer_frames - padding;
        if (frames_available == 0U) return true;

        BYTE* render_data = nullptr;
        result = resources.render_client->GetBuffer(frames_available, &render_data);
        if (FAILED(result)) {
            report_runtime_failure(describe_hresult("IAudioRenderClient::GetBuffer", result), result);
            return false;
        }
        if (render_data == nullptr) {
            // A successful GetBuffer still acquires the endpoint buffer. Even
            // when a broken driver returns a null data pointer, release that
            // acquisition exactly once as silent before leaving the render loop.
            HRESULT release_result = S_OK;
            const bool release_succeeded = detail::release_wasapi_buffer(
                true,
                false,
                [&](detail::WasapiBufferReleaseMode mode) {
                    const DWORD flags = mode == detail::WasapiBufferReleaseMode::Silent
                        ? AUDCLNT_BUFFERFLAGS_SILENT
                        : 0U;
                    release_result = resources.render_client->ReleaseBuffer(frames_available, flags);
                    return SUCCEEDED(release_result);
                });
            const std::string message = !release_succeeded
                ? describe_hresult("IAudioRenderClient::ReleaseBuffer(null buffer)", release_result)
                : "IAudioRenderClient::GetBuffer returned a null buffer; the acquired buffer was released silently.";
            report_runtime_failure(
                message,
                !release_succeeded ? release_result : E_POINTER);
            return false;
        }

        for (std::uint32_t channel = 0; channel < resources.channel_count; ++channel) {
            std::fill_n(resources.output_channel_pointers[channel], frames_available, 0.0F);
        }

        if (callback != nullptr) {
            const AudioCallbackData callback_data{
                nullptr,
                resources.output_channel_pointers.data(),
                0U,
                resources.channel_count,
                frames_available};
            callback(callback_user_data, callback_data);
        }

        const auto render_capacity =
            static_cast<std::size_t>(frames_available) * resources.active_format()->nBlockAlign;
        const bool converted = convert_planar_float_to_interleaved(
            resources.output_channel_views.data(),
            resources.channel_count,
            frames_available,
            resources.pcm_format,
            reinterpret_cast<std::byte*>(render_data),
            render_capacity);

        HRESULT release_result = S_OK;
        const bool release_succeeded = detail::release_wasapi_buffer(
            true,
            converted,
            [&](detail::WasapiBufferReleaseMode mode) {
                const DWORD flags = mode == detail::WasapiBufferReleaseMode::Silent
                    ? AUDCLNT_BUFFERFLAGS_SILENT
                    : 0U;
                release_result = resources.render_client->ReleaseBuffer(frames_available, flags);
                return SUCCEEDED(release_result);
            });
        if (!release_succeeded) {
            report_runtime_failure(
                describe_hresult("IAudioRenderClient::ReleaseBuffer", release_result),
                release_result);
            return false;
        }
        if (!converted) {
            report_runtime_failure("WASAPI PCM conversion rejected the negotiated render format.");
            return false;
        }
        return true;
    }

    [[nodiscard]] bool stop_was_requested() const noexcept {
        return stop_requested.load(std::memory_order_acquire);
    }

    void render_loop(const WorkerResources& resources) {
        HANDLE wait_handles[2] = {resources.local_stop_event, resources.local_render_event};
        constexpr DWORD stop_poll_interval_ms = 250U;
        for (;;) {
            const DWORD wait_result = WaitForMultipleObjects(
                2U, wait_handles, FALSE, stop_poll_interval_ms);
            const auto outcome = detail::classify_wasapi_wait_result(
                wait_result,
                WAIT_OBJECT_0,
                WAIT_OBJECT_0 + 1U,
                WAIT_TIMEOUT,
                WAIT_FAILED);

            if (outcome == detail::WasapiWaitOutcome::Failed) {
                const DWORD wait_error = GetLastError();
                report_runtime_failure(
                    "WASAPI event wait failed. Win32 error: " + std::to_string(wait_error));
                return;
            }
            if (detail::wasapi_should_stop_render_worker(
                    outcome == detail::WasapiWaitOutcome::StopSignaled,
                    stop_was_requested())) {
                return;
            }
            if (outcome == detail::WasapiWaitOutcome::Timeout) continue;
            if (outcome == detail::WasapiWaitOutcome::Unexpected) {
                report_runtime_failure("WASAPI event wait returned an unexpected result.");
                return;
            }
            if (!render_one_buffer(resources)) return;
        }
    }

    [[nodiscard]] bool initialize_endpoint(WorkerResources& resources) {
        HRESULT result = CoCreateInstance(
            __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&resources.enumerator));
        if (FAILED(result)) {
            report_initialization_failure(describe_hresult("CoCreateInstance(MMDeviceEnumerator)", result), result);
            return false;
        }
        if (!resources.enumerator) {
            report_initialization_failure(
                "CoCreateInstance(MMDeviceEnumerator) succeeded but returned a null interface.");
            return false;
        }

        result = endpoint_id.empty()
            ? resources.enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &resources.device)
            : resources.enumerator->GetDevice(endpoint_id.c_str(), &resources.device);
        if (FAILED(result)) {
            report_initialization_failure(describe_hresult("Resolve WASAPI render endpoint", result), result);
            return false;
        }
        if (!resources.device) {
            report_initialization_failure(
                "Resolving the WASAPI render endpoint succeeded but returned a null device interface.");
            return false;
        }

        // Capture the exact endpoint ID so later notifications can be filtered
        // without COM calls, allocations or synchronization inside callbacks.
        LPWSTR raw_endpoint_id = nullptr;
        result = resources.device->GetId(&raw_endpoint_id);
        std::unique_ptr<wchar_t, TaskMemStringDeleter> owned_endpoint_id(raw_endpoint_id);
        if (FAILED(result)) {
            report_initialization_failure(
                describe_hresult("IMMDevice::GetId(active render endpoint)", result), result);
            return false;
        }
        if (!owned_endpoint_id) {
            report_initialization_failure(
                "IMMDevice::GetId succeeded but returned a null endpoint ID.");
            return false;
        }
        resources.active_endpoint_id.assign(owned_endpoint_id.get());

        auto* notification_client = new (std::nothrow) WasapiEndpointNotificationClient(
            resources.active_endpoint_id, endpoint_id.empty(), device_change_pending);
        if (notification_client == nullptr) {
            report_initialization_failure(
                "Unable to allocate the WASAPI endpoint notification client.");
            return false;
        }
        resources.notification_client.Attach(
            static_cast<IMMNotificationClient*>(notification_client));
        result = resources.enumerator->RegisterEndpointNotificationCallback(
            resources.notification_client.Get());
        if (FAILED(result)) {
            report_initialization_failure(
                describe_hresult("IMMDeviceEnumerator::RegisterEndpointNotificationCallback", result),
                result);
            return false;
        }
        resources.notifications_registered = true;

        // Close the resolve/register race: an endpoint can change between
        // GetDevice()/GetDefaultAudioEndpoint() and notification registration.
        DWORD endpoint_state = 0U;
        result = resources.device->GetState(&endpoint_state);
        if (FAILED(result)) {
            report_initialization_failure(
                describe_hresult("IMMDevice::GetState(active render endpoint)", result), result);
            return false;
        }
        if ((endpoint_state & DEVICE_STATE_ACTIVE) == 0U) {
            device_change_pending.store(true, std::memory_order_release);
        }

        // For the default-device mode, verify that the endpoint resolved before
        // registration is still the eConsole default after notifications are live.
        if (endpoint_id.empty()) {
            const auto current_default_id = default_render_device_id(resources.enumerator.Get());
            if (current_default_id.empty() || current_default_id != resources.active_endpoint_id) {
                device_change_pending.store(true, std::memory_order_release);
            }
        }

        result = resources.device->Activate(
            __uuidof(IAudioClient), CLSCTX_ALL, nullptr, &resources.audio_client);
        if (FAILED(result)) {
            report_initialization_failure(describe_hresult("IMMDevice::Activate(IAudioClient)", result), result);
            return false;
        }
        if (!resources.audio_client) {
            report_initialization_failure(
                "IMMDevice::Activate(IAudioClient) succeeded but returned a null interface.");
            return false;
        }
        return true;
    }

    [[nodiscard]] bool select_render_format(WorkerResources& resources) {
        WAVEFORMATEX* raw_mix_format = nullptr;
        HRESULT result = resources.audio_client->GetMixFormat(&raw_mix_format);
        std::unique_ptr<WAVEFORMATEX, TaskMemDeleter> mix_format(raw_mix_format);
        if (FAILED(result)) {
            report_initialization_failure(describe_hresult("IAudioClient::GetMixFormat", result), result);
            return false;
        }
        if (mix_format == nullptr) {
            report_initialization_failure(
                "IAudioClient::GetMixFormat succeeded but returned a null format descriptor.");
            return false;
        }

        WAVEFORMATEXTENSIBLE desired{};
        desired.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        desired.Format.nChannels = static_cast<WORD>(requested.output_channels);
        desired.Format.nSamplesPerSec = static_cast<DWORD>(requested.sample_rate);
        desired.Format.wBitsPerSample = 32U;
        desired.Format.nBlockAlign = static_cast<WORD>(requested.output_channels * 4U);
        desired.Format.nAvgBytesPerSec =
            desired.Format.nSamplesPerSec * desired.Format.nBlockAlign;
        desired.Format.cbSize =
            static_cast<WORD>(sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX));
        desired.Samples.wValidBitsPerSample = 32U;
        desired.dwChannelMask = requested.output_channels == 1U
            ? SPEAKER_FRONT_CENTER
            : SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
        desired.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

        WAVEFORMATEX* raw_closest_match = nullptr;
        HRESULT support_result = AUDCLNT_E_UNSUPPORTED_FORMAT;
        if (requested.output_channels <= 2U) {
            support_result = resources.audio_client->IsFormatSupported(
                AUDCLNT_SHAREMODE_SHARED, &desired.Format, &raw_closest_match);
        }
        std::unique_ptr<WAVEFORMATEX, TaskMemDeleter> closest_match(raw_closest_match);

        // Only AUDCLNT_E_UNSUPPORTED_FORMAT means the requested format was
        // rejected normally and the endpoint mix format should be used. Other
        // HRESULTs indicate a real negotiation failure and must not be masked
        // by silently falling back to GetMixFormat().
        if (FAILED(support_result) &&
            support_result != AUDCLNT_E_UNSUPPORTED_FORMAT) {
            report_initialization_failure(
                describe_hresult("IAudioClient::IsFormatSupported", support_result), support_result);
            return false;
        }
        if (support_result == S_FALSE && !closest_match) {
            report_initialization_failure(
                "IAudioClient::IsFormatSupported returned S_FALSE without a closest-match format.");
            return false;
        }

        const WAVEFORMATEX* selected_format = mix_format.get();
        if (support_result == S_OK) selected_format = &desired.Format;
        else if (support_result == S_FALSE) selected_format = closest_match.get();

        const auto selected_size = wave_format_size(selected_format);
        if (selected_size < sizeof(WAVEFORMATEX) || selected_size > 1024U) {
            report_initialization_failure("WASAPI returned an invalid wave format descriptor.");
            return false;
        }
        resources.selected_format_storage.resize(selected_size);
        std::memcpy(resources.selected_format_storage.data(), selected_format, selected_size);

        if (!detail::decode_wasapi_wave_format(
                resources.active_format(), resources.pcm_format, resources.channel_count)) {
            report_initialization_failure(
                "Unsupported WASAPI format. Supported formats: Float32, PCM16, PCM24 and PCM32.");
            return false;
        }
        if (resources.channel_count != requested.output_channels) {
            report_initialization_failure(
                "WASAPI selected a different channel count than requested; channel mapping is not implemented.");
            return false;
        }
        return true;
    }

    [[nodiscard]] bool initialize_render_stream(WorkerResources& resources) {
        resources.local_render_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (resources.local_render_event == nullptr) {
            const DWORD error = GetLastError();
            report_initialization_failure(
                "Unable to create WASAPI render event. Win32 error: " + std::to_string(error));
            return false;
        }

        resources.local_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (resources.local_stop_event == nullptr) {
            const DWORD error = GetLastError();
            report_initialization_failure(
                "Unable to create WASAPI stop event. Win32 error: " + std::to_string(error));
            return false;
        }
        {
            std::scoped_lock lock(mutex);
            render_event = resources.local_render_event;
            stop_event = resources.local_stop_event;
        }

        HRESULT result = resources.audio_client->Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_NOPERSIST,
            0,
            0,
            resources.active_format(),
            nullptr);
        if (FAILED(result)) {
            report_initialization_failure(describe_hresult("IAudioClient::Initialize(shared/event)", result), result);
            return false;
        }

        result = resources.audio_client->SetEventHandle(resources.local_render_event);
        if (FAILED(result)) {
            report_initialization_failure(describe_hresult("IAudioClient::SetEventHandle", result), result);
            return false;
        }

        result = resources.audio_client->GetBufferSize(&resources.buffer_frames);
        if (FAILED(result)) {
            report_initialization_failure(describe_hresult("IAudioClient::GetBufferSize", result), result);
            return false;
        }
        if (resources.buffer_frames == 0U) {
            report_initialization_failure(
                "IAudioClient::GetBufferSize succeeded but returned a zero-frame endpoint buffer.");
            return false;
        }

        result = resources.audio_client->GetService(IID_PPV_ARGS(&resources.render_client));
        if (FAILED(result)) {
            report_initialization_failure(
                describe_hresult("IAudioClient::GetService(IAudioRenderClient)", result), result);
            return false;
        }
        if (!resources.render_client) {
            report_initialization_failure(
                "IAudioClient::GetService(IAudioRenderClient) succeeded but returned a null interface.");
            return false;
        }

        BYTE* initial_render_data = nullptr;
        result = resources.render_client->GetBuffer(resources.buffer_frames, &initial_render_data);
        if (FAILED(result)) {
            report_initialization_failure(
                describe_hresult("IAudioRenderClient::GetBuffer(initial silence)", result), result);
            return false;
        }
        // The priming buffer is always intentionally silent. Once GetBuffer
        // succeeds, every path must release the acquisition exactly once.
        HRESULT initial_release_result = S_OK;
        const bool initial_release_succeeded = detail::release_wasapi_buffer(
            true,
            false,
            [&](detail::WasapiBufferReleaseMode mode) {
                const DWORD flags = mode == detail::WasapiBufferReleaseMode::Silent
                    ? AUDCLNT_BUFFERFLAGS_SILENT
                    : 0U;
                initial_release_result = resources.render_client->ReleaseBuffer(
                    resources.buffer_frames, flags);
                return SUCCEEDED(initial_release_result);
            });
        if (initial_render_data == nullptr) {
            const std::string message = !initial_release_succeeded
                ? describe_hresult(
                    "IAudioRenderClient::ReleaseBuffer(initial null buffer)", initial_release_result)
                : "IAudioRenderClient::GetBuffer(initial silence) returned a null buffer; "
                  "the acquired buffer was released silently.";
            report_initialization_failure(
                message,
                !initial_release_succeeded ? initial_release_result : E_POINTER);
            return false;
        }
        if (!initial_release_succeeded) {
            report_initialization_failure(
                describe_hresult("IAudioRenderClient::ReleaseBuffer(initial silence)", initial_release_result),
                initial_release_result);
            return false;
        }
        return true;
    }

    void allocate_render_buffers(WorkerResources& resources) {
        const auto samples_count =
            static_cast<std::size_t>(resources.buffer_frames) *
            static_cast<std::size_t>(resources.channel_count);
        resources.planar_storage.resize(samples_count);
        resources.output_channel_pointers.resize(resources.channel_count);
        resources.output_channel_views.resize(resources.channel_count);
        for (std::uint32_t channel = 0; channel < resources.channel_count; ++channel) {
            resources.output_channel_pointers[channel] =
                resources.planar_storage.data() +
                static_cast<std::size_t>(channel) * resources.buffer_frames;
            resources.output_channel_views[channel] = resources.output_channel_pointers[channel];
        }
    }

    [[nodiscard]] bool initialize_worker(WorkerResources& resources) {
        if (!initialize_endpoint(resources)) return false;
        if (!select_render_format(resources)) return false;
        if (!initialize_render_stream(resources)) return false;

        AudioDeviceConfig negotiated = requested;
        negotiated.sample_rate = static_cast<double>(resources.active_format()->nSamplesPerSec);
        negotiated.block_size = resources.buffer_frames;
        negotiated.input_channels = 0U;
        negotiated.output_channels = resources.channel_count;
        if (!negotiated.is_valid()) {
            report_initialization_failure(
                "WASAPI negotiated an invalid sample rate, block size or channel configuration.");
            return false;
        }

        // Validate endpoint-controlled dimensions before multiplying them or
        // allocating the planar callback buffers. AudioEngine also validates
        // the returned config, but that happens after backend initialization.
        allocate_render_buffers(resources);
        report_initialization_success(negotiated);
        return true;
    }

    [[nodiscard]] bool wait_for_start_request() {
        bool cancelled = false;
        {
            std::unique_lock lock(mutex);
            detail::wait_for_wasapi_completion(
                [this] {
                    return detail::wasapi_start_request_wait_completed(
                        start_requested,
                        stop_requested.load(std::memory_order_acquire));
                },
                [this, &lock] {
                    // Stop is published before mutex acquisition so it remains
                    // observable even if notification races the wait transition.
                    (void)condition.wait_for(lock, std::chrono::milliseconds(100));
                });
            cancelled = stop_requested.load(std::memory_order_acquire);
            if (cancelled) {
                start_completed = true;
                start_succeeded = false;
                start_error = "WASAPI start was cancelled before the stream started.";
            }
        }
        if (cancelled) condition.notify_all();
        return !cancelled;
    }

    [[nodiscard]] bool start_audio_client(WorkerResources& resources) {
        if (device_change_pending.load(std::memory_order_acquire)) {
            report_start_rejection(
                "The WASAPI endpoint changed before stream startup; initialize the backend again.");
            return false;
        }

        resources.mmcss_handle = AvSetMmThreadCharacteristicsW(L"Pro Audio", &mmcss_task_index);
        if (resources.mmcss_handle != nullptr) {
            (void)AvSetMmThreadPriority(resources.mmcss_handle, AVRT_PRIORITY_HIGH);
        }

        const HRESULT result = resources.audio_client->Start();
        return detail::record_wasapi_start_result(
            SUCCEEDED(result),
            resources.client_started,
            [this, result] { report_start_result(result); });
    }

    void cleanup_worker_resources(WorkerResources& resources) noexcept {
        if (resources.notifications_registered &&
            resources.enumerator &&
            resources.notification_client) {
            const HRESULT unregister_result =
                resources.enumerator->UnregisterEndpointNotificationCallback(
                    resources.notification_client.Get());
            if (FAILED(unregister_result)) {
                try {
                    report_runtime_failure(
                        describe_hresult(
                            "IMMDeviceEnumerator::UnregisterEndpointNotificationCallback",
                            unregister_result),
                        unregister_result);
                } catch (...) {
                    publish_worker_failure_fallback();
                }
            }
            resources.notifications_registered = false;
        }
        if (resources.client_started && resources.audio_client) {
            HRESULT stop_result = E_UNEXPECTED;
            (void)detail::run_wasapi_cleanup_noexcept(
                [&]() noexcept {
                    stop_result = resources.audio_client->Stop();
                    return SUCCEEDED(stop_result);
                },
                [&]() noexcept {
                    try {
                        report_runtime_failure(describe_hresult("IAudioClient::Stop", stop_result), stop_result);
                    } catch (...) {
                        publish_worker_failure_fallback();
                    }
                });
            resources.client_started = false;
        }
        if (resources.mmcss_handle != nullptr) {
            DWORD revert_error = ERROR_GEN_FAILURE;
            (void)detail::run_wasapi_cleanup_noexcept(
                [&]() noexcept {
                    if (AvRevertMmThreadCharacteristics(resources.mmcss_handle)) return true;
                    revert_error = GetLastError();
                    return false;
                },
                [&]() noexcept {
                    report_win32_cleanup_failure_noexcept(
                        "AvRevertMmThreadCharacteristics", revert_error);
                });
            resources.mmcss_handle = nullptr;
        }
        close_worker_events(resources.local_render_event, resources.local_stop_event);
        resources.local_render_event = nullptr;
        resources.local_stop_event = nullptr;
    }

    void run_worker() noexcept {
        ComApartment apartment;
        WorkerResources resources;
        try {
            if (!apartment.usable()) {
                report_initialization_failure(describe_hresult("CoInitializeEx", apartment.result), apartment.result);
                return;
            }

            if (!initialize_worker(resources)) {
                cleanup_worker_resources(resources);
                return;
            }
            if (!wait_for_start_request()) {
                cleanup_worker_resources(resources);
                return;
            }
            if (!start_audio_client(resources)) {
                cleanup_worker_resources(resources);
                return;
            }

            render_loop(resources);
            cleanup_worker_resources(resources);
        } catch (const std::exception&) {
            report_worker_exception_noexcept("WASAPI worker exception.");
            cleanup_worker_resources(resources);
        } catch (...) {
            report_worker_exception_noexcept("WASAPI worker raised a non-standard exception.");
            cleanup_worker_resources(resources);
        }
    }

private:
    DWORD mmcss_task_index{0U};
};

WasapiRenderBackend::WasapiRenderBackend(std::wstring endpoint_id)
    : impl_(std::make_unique<Impl>(std::move(endpoint_id))) {}

WasapiRenderBackend::~WasapiRenderBackend() { shutdown(); }

Result<std::vector<WasapiDeviceInfo>> WasapiRenderBackend::enumerate_output_devices() {
    try {
        ComApartment apartment;
        if (!apartment.usable()) {
            return Result<std::vector<WasapiDeviceInfo>>::failure(
                ErrorCode::Backend, describe_hresult("CoInitializeEx", apartment.result));
        }

        ComPtr<IMMDeviceEnumerator> enumerator;
        HRESULT result = CoCreateInstance(
            __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
        if (FAILED(result)) {
            return Result<std::vector<WasapiDeviceInfo>>::failure(
                ErrorCode::Backend, describe_hresult("CoCreateInstance(MMDeviceEnumerator)", result));
        }
        if (!enumerator) {
            return Result<std::vector<WasapiDeviceInfo>>::failure(
                ErrorCode::Backend,
                "CoCreateInstance(MMDeviceEnumerator) succeeded but returned a null interface.");
        }

        ComPtr<IMMDeviceCollection> collection;
        result = enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection);
        if (FAILED(result)) {
            return Result<std::vector<WasapiDeviceInfo>>::failure(
                ErrorCode::Backend, describe_hresult("IMMDeviceEnumerator::EnumAudioEndpoints", result));
        }
        if (!collection) {
            return Result<std::vector<WasapiDeviceInfo>>::failure(
                ErrorCode::Backend,
                "IMMDeviceEnumerator::EnumAudioEndpoints succeeded but returned a null collection.");
        }

        const auto default_id = default_render_device_id(enumerator.Get());
        UINT count = 0U;
        result = collection->GetCount(&count);
        if (FAILED(result)) {
            return Result<std::vector<WasapiDeviceInfo>>::failure(
                ErrorCode::Backend, describe_hresult("IMMDeviceCollection::GetCount", result));
        }

        std::vector<WasapiDeviceInfo> devices;
        devices.reserve(count);
        for (UINT index = 0U; index < count; ++index) {
            ComPtr<IMMDevice> device;
            if (FAILED(collection->Item(index, &device)) || !device) continue;

            LPWSTR raw_id = nullptr;
            const HRESULT id_result = device->GetId(&raw_id);
            std::unique_ptr<wchar_t, TaskMemStringDeleter> owned_id(raw_id);
            if (FAILED(id_result) || !owned_id) continue;

            std::wstring id(owned_id.get());
            devices.push_back(WasapiDeviceInfo{id, device_friendly_name(device.Get(), id), id == default_id});
        }

        return Result<std::vector<WasapiDeviceInfo>>::success(std::move(devices));
    } catch (const std::bad_alloc&) {
        return Result<std::vector<WasapiDeviceInfo>>::failure(
            ErrorCode::Internal,
            "Insufficient memory to enumerate WASAPI output devices.");
    } catch (const std::exception& exception) {
        return Result<std::vector<WasapiDeviceInfo>>::failure(
            ErrorCode::Backend,
            std::string("Unable to enumerate WASAPI output devices: ") + exception.what());
    } catch (...) {
        return Result<std::vector<WasapiDeviceInfo>>::failure(
            ErrorCode::Backend,
            "Unable to enumerate WASAPI output devices due to an unknown exception.");
    }
}

Result<void> WasapiRenderBackend::initialize(
    const AudioDeviceConfig& config, AudioCallback callback, void* user_data) {
    return impl_->initialize_backend(config, callback, user_data);
}

Result<void> WasapiRenderBackend::start() { return impl_->start_backend(); }

AudioDeviceConfig WasapiRenderBackend::negotiated_config(
    const AudioDeviceConfig& requested) const noexcept {
    return impl_->actual.sample_rate > 0.0 ? impl_->actual : requested;
}

Result<void> WasapiRenderBackend::stop() { return impl_->stop_backend(); }

void WasapiRenderBackend::shutdown() noexcept { impl_->shutdown_backend(); }

bool WasapiRenderBackend::has_runtime_error() const noexcept {
    return impl_->runtime_failed.load(std::memory_order_acquire);
}

AudioBackendFailureKind WasapiRenderBackend::runtime_failure_kind() const noexcept {
    return impl_->runtime_failure.load(std::memory_order_acquire);
}

bool WasapiRenderBackend::has_device_change_pending() const noexcept {
    return impl_->device_change_pending.load(std::memory_order_acquire);
}

} // namespace vmsound::audio

#endif // _WIN32
