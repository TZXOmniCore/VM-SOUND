#ifdef _WIN32

#include "platform/windows/wasapi_render_backend.hpp"
#include "platform/windows/wasapi_failure_classification.hpp"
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
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>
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

[[nodiscard]] bool decode_wave_format(
    const WAVEFORMATEX* format, PcmSampleFormat& pcm, std::uint32_t& channel_count) noexcept {
    if (format == nullptr || format->nChannels == 0U || format->nSamplesPerSec == 0U) return false;

    channel_count = format->nChannels;
    WORD tag = format->wFormatTag;
    const WORD bits = format->wBitsPerSample;

    if (tag == WAVE_FORMAT_EXTENSIBLE) {
        if (format->cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) return false;
        const auto* extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(format);
        if (extensible->Samples.wValidBitsPerSample != bits) return false;
        if (IsEqualGUID(extensible->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) {
            tag = WAVE_FORMAT_IEEE_FLOAT;
        } else if (IsEqualGUID(extensible->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) {
            tag = WAVE_FORMAT_PCM;
        } else {
            return false;
        }
    }

    if (tag == WAVE_FORMAT_IEEE_FLOAT && bits == 32U) {
        pcm = {PcmEncoding::Float32, 4U};
    } else if (tag == WAVE_FORMAT_PCM && bits == 16U) {
        pcm = {PcmEncoding::Signed16, 2U};
    } else if (tag == WAVE_FORMAT_PCM && bits == 24U) {
        pcm = {PcmEncoding::Signed24, 3U};
    } else if (tag == WAVE_FORMAT_PCM && bits == 32U) {
        pcm = {PcmEncoding::Signed32, 4U};
    } else {
        return false;
    }

    return format->nBlockAlign ==
        static_cast<std::uint32_t>(format->nChannels) * pcm.bytes_per_sample;
}

[[nodiscard]] std::wstring device_friendly_name(IMMDevice* device, const std::wstring& fallback) {
    ComPtr<IPropertyStore> properties;
    if (FAILED(device->OpenPropertyStore(STGM_READ, &properties))) return fallback;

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
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device))) return {};
    LPWSTR raw_id = nullptr;
    const HRESULT id_result = device->GetId(&raw_id);
    std::unique_ptr<wchar_t, TaskMemStringDeleter> owned_id(raw_id);
    if (FAILED(id_result) || !owned_id) return {};
    return std::wstring(owned_id.get());
}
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
    bool stop_requested{false};
    std::string runtime_error;
    std::atomic_bool runtime_failed{false};
    std::atomic<AudioBackendFailureKind> runtime_failure{AudioBackendFailureKind::None};

    HANDLE render_event{nullptr};
    HANDLE stop_event{nullptr};

    struct RenderContext {
        IAudioClient* audio_client{nullptr};
        IAudioRenderClient* render_client{nullptr};
        HANDLE stop_event{nullptr};
        HANDLE render_event{nullptr};
        UINT32 buffer_frames{0U};
        const WAVEFORMATEX* active_format{nullptr};
        PcmSampleFormat pcm_format{};
        std::uint32_t channel_count{0U};
        std::vector<float*>* output_channel_pointers{nullptr};
        const std::vector<const float*>* output_channel_views{nullptr};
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
            stop_requested = false;
            runtime_error.clear();
            runtime_failure.store(AudioBackendFailureKind::None, std::memory_order_release);
            runtime_failed.store(false, std::memory_order_release);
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
            condition.wait(lock, [this] { return initialization_completed; });
            initialization_ok = initialization_succeeded;
            initialization_message = initialization_error;
        }
        if (!initialization_ok) {
            if (worker.joinable()) worker.join();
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
        start_requested = true;
        condition.notify_all();
        condition.wait(lock, [this] { return start_completed || !runtime_error.empty(); });
        if (!runtime_error.empty() && !start_completed) {
            return Result<void>::failure(ErrorCode::Backend, runtime_error);
        }
        if (!start_succeeded) return Result<void>::failure(ErrorCode::Backend, start_error);
        return Result<void>::success();
    }

    [[nodiscard]] Result<void> stop_backend() {
        {
            std::scoped_lock lock(mutex);
            if (!worker.joinable()) return Result<void>::success();
            stop_requested = true;
            // The worker clears/closes this handle under this same mutex.
            if (stop_event != nullptr) SetEvent(stop_event);
            condition.notify_all();
        }
        if (worker.joinable() && worker.get_id() != std::this_thread::get_id()) worker.join();

        std::scoped_lock lock(mutex);
        if (!runtime_error.empty()) return Result<void>::failure(ErrorCode::Backend, runtime_error);
        return Result<void>::success();
    }

    void shutdown_backend() noexcept { (void)stop_backend(); }

    void report_initialization_failure(const std::string& message) {
        {
            std::scoped_lock lock(mutex);
            initialization_completed = true;
            initialization_succeeded = false;
            initialization_error = message;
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
            start_completed = true;
            start_succeeded = SUCCEEDED(result);
            if (FAILED(result)) start_error = describe_hresult("IAudioClient::Start", result);
        }
        condition.notify_all();
    }

    void report_runtime_failure(
        const std::string& message,
        AudioBackendFailureKind kind = AudioBackendFailureKind::Other) {
        {
            std::scoped_lock lock(mutex);
            if (runtime_error.empty()) {
                runtime_error = message;
                runtime_failure.store(kind, std::memory_order_release);
            }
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
                if (runtime_error.empty()) {
                    runtime_error = message;
                    runtime_failure.store(AudioBackendFailureKind::Other, std::memory_order_release);
                }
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

    void close_worker_events(HANDLE local_render_event, HANDLE local_stop_event) noexcept {
        {
            std::scoped_lock lock(mutex);
            if (render_event == local_render_event) render_event = nullptr;
            if (stop_event == local_stop_event) stop_event = nullptr;
        }
        if (local_render_event != nullptr) CloseHandle(local_render_event);
        if (local_stop_event != nullptr) CloseHandle(local_stop_event);
    }

    [[nodiscard]] bool render_one_buffer(const RenderContext& context) {
        UINT32 padding = 0U;
        HRESULT result = context.audio_client->GetCurrentPadding(&padding);
        if (FAILED(result)) {
            report_runtime_failure(describe_hresult("IAudioClient::GetCurrentPadding", result), result);
            return false;
        }
        if (padding > context.buffer_frames) {
            report_runtime_failure("WASAPI reported padding larger than the endpoint buffer.");
            return false;
        }

        const UINT32 frames_available = context.buffer_frames - padding;
        if (frames_available == 0U) return true;

        BYTE* render_data = nullptr;
        result = context.render_client->GetBuffer(frames_available, &render_data);
        if (FAILED(result)) {
            report_runtime_failure(describe_hresult("IAudioRenderClient::GetBuffer", result), result);
            return false;
        }
        if (render_data == nullptr) {
            report_runtime_failure("IAudioRenderClient::GetBuffer returned a null buffer.");
            return false;
        }

        for (std::uint32_t channel = 0; channel < context.channel_count; ++channel) {
            std::fill_n((*context.output_channel_pointers)[channel], frames_available, 0.0F);
        }

        if (callback != nullptr) {
            const AudioCallbackData callback_data{
                nullptr,
                context.output_channel_pointers->data(),
                0U,
                context.channel_count,
                frames_available};
            callback(callback_user_data, callback_data);
        }

        const auto render_capacity =
            static_cast<std::size_t>(frames_available) * context.active_format->nBlockAlign;
        const bool converted = convert_planar_float_to_interleaved(
            context.output_channel_views->data(),
            context.channel_count,
            frames_available,
            context.pcm_format,
            reinterpret_cast<std::byte*>(render_data),
            render_capacity);

        const DWORD release_flags = converted ? 0U : AUDCLNT_BUFFERFLAGS_SILENT;
        const HRESULT release_result =
            context.render_client->ReleaseBuffer(frames_available, release_flags);
        if (FAILED(release_result)) {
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

    void render_loop(const RenderContext& context) {
        HANDLE wait_handles[2] = {context.stop_event, context.render_event};
        for (;;) {
            const DWORD wait_result = WaitForMultipleObjects(2U, wait_handles, FALSE, INFINITE);
            if (wait_result == WAIT_OBJECT_0) return;
            if (wait_result == WAIT_FAILED) {
                report_runtime_failure(
                    "WASAPI event wait failed. Win32 error: " + std::to_string(GetLastError()));
                return;
            }
            if (wait_result != WAIT_OBJECT_0 + 1U) {
                report_runtime_failure("WASAPI event wait returned an unexpected result.");
                return;
            }
            if (!render_one_buffer(context)) return;
        }
    }

    void run_worker() noexcept {
        ComApartment apartment;
        if (!apartment.usable()) {
            report_initialization_failure(describe_hresult("CoInitializeEx", apartment.result));
            return;
        }

        ComPtr<IMMDeviceEnumerator> enumerator;
        ComPtr<IMMDevice> device;
        ComPtr<IAudioClient> audio_client;
        ComPtr<IAudioRenderClient> render_client;
        HANDLE local_render_event = nullptr;
        HANDLE local_stop_event = nullptr;
        HANDLE mmcss_handle = nullptr;
        bool client_started = false;

        std::vector<std::byte> selected_format_storage;
        std::vector<float> planar_storage;
        std::vector<float*> output_channel_pointers;
        std::vector<const float*> output_channel_views;

        auto cleanup = [&] {
            if (client_started && audio_client) {
                const HRESULT stop_result = audio_client->Stop();
                if (FAILED(stop_result)) {
                    report_runtime_failure(describe_hresult("IAudioClient::Stop", stop_result), stop_result);
                }
                client_started = false;
            }
            if (mmcss_handle != nullptr) {
                AvRevertMmThreadCharacteristics(mmcss_handle);
                mmcss_handle = nullptr;
            }
            close_worker_events(local_render_event, local_stop_event);
            local_render_event = nullptr;
            local_stop_event = nullptr;
        };

        try {
            HRESULT result = CoCreateInstance(
                __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
            if (FAILED(result)) {
                report_initialization_failure(describe_hresult("CoCreateInstance(MMDeviceEnumerator)", result));
                cleanup();
                return;
            }

            result = endpoint_id.empty()
                ? enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)
                : enumerator->GetDevice(endpoint_id.c_str(), &device);
            if (FAILED(result)) {
                report_initialization_failure(describe_hresult("Resolve WASAPI render endpoint", result));
                cleanup();
                return;
            }

            result = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &audio_client);
            if (FAILED(result)) {
                report_initialization_failure(describe_hresult("IMMDevice::Activate(IAudioClient)", result));
                cleanup();
                return;
            }

            WAVEFORMATEX* raw_mix_format = nullptr;
            result = audio_client->GetMixFormat(&raw_mix_format);
            std::unique_ptr<WAVEFORMATEX, TaskMemDeleter> mix_format(raw_mix_format);
            if (FAILED(result) || mix_format == nullptr) {
                report_initialization_failure(describe_hresult("IAudioClient::GetMixFormat", result));
                cleanup();
                return;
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
                support_result = audio_client->IsFormatSupported(
                    AUDCLNT_SHAREMODE_SHARED, &desired.Format, &raw_closest_match);
            }
            std::unique_ptr<WAVEFORMATEX, TaskMemDeleter> closest_match(raw_closest_match);

            const WAVEFORMATEX* selected_format = mix_format.get();
            if (support_result == S_OK) selected_format = &desired.Format;
            else if (support_result == S_FALSE && closest_match) selected_format = closest_match.get();

            const auto selected_size = wave_format_size(selected_format);
            if (selected_size < sizeof(WAVEFORMATEX) || selected_size > 1024U) {
                report_initialization_failure("WASAPI returned an invalid wave format descriptor.");
                cleanup();
                return;
            }
            selected_format_storage.resize(selected_size);
            std::memcpy(selected_format_storage.data(), selected_format, selected_size);
            const auto* active_format =
                reinterpret_cast<const WAVEFORMATEX*>(selected_format_storage.data());

            PcmSampleFormat pcm_format{};
            std::uint32_t channel_count = 0U;
            if (!decode_wave_format(active_format, pcm_format, channel_count)) {
                report_initialization_failure(
                    "Unsupported WASAPI format. Supported formats: Float32, PCM16, PCM24 and PCM32.");
                cleanup();
                return;
            }
            if (channel_count != requested.output_channels) {
                report_initialization_failure(
                    "WASAPI selected a different channel count than requested; channel mapping is not implemented.");
                cleanup();
                return;
            }

            local_render_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            local_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (local_render_event == nullptr || local_stop_event == nullptr) {
                const auto error = GetLastError();
                report_initialization_failure(
                    "Unable to create WASAPI event handles. Win32 error: " + std::to_string(error));
                cleanup();
                return;
            }
            {
                std::scoped_lock lock(mutex);
                render_event = local_render_event;
                stop_event = local_stop_event;
            }

            result = audio_client->Initialize(
                AUDCLNT_SHAREMODE_SHARED,
                AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_NOPERSIST,
                0, 0, active_format, nullptr);
            if (FAILED(result)) {
                report_initialization_failure(describe_hresult("IAudioClient::Initialize(shared/event)", result));
                cleanup();
                return;
            }

            result = audio_client->SetEventHandle(local_render_event);
            if (FAILED(result)) {
                report_initialization_failure(describe_hresult("IAudioClient::SetEventHandle", result));
                cleanup();
                return;
            }

            UINT32 buffer_frames = 0U;
            result = audio_client->GetBufferSize(&buffer_frames);
            if (FAILED(result) || buffer_frames == 0U) {
                report_initialization_failure(describe_hresult("IAudioClient::GetBufferSize", result));
                cleanup();
                return;
            }

            result = audio_client->GetService(IID_PPV_ARGS(&render_client));
            if (FAILED(result)) {
                report_initialization_failure(describe_hresult("IAudioClient::GetService(IAudioRenderClient)", result));
                cleanup();
                return;
            }

            // Prime the shared endpoint buffer with silence before Start.
            // Microsoft recommends loading the initial render buffer to avoid startup glitches.
            BYTE* initial_render_data = nullptr;
            result = render_client->GetBuffer(buffer_frames, &initial_render_data);
            if (FAILED(result) || initial_render_data == nullptr) {
                report_initialization_failure(
                    describe_hresult("IAudioRenderClient::GetBuffer(initial silence)", result));
                cleanup();
                return;
            }
            result = render_client->ReleaseBuffer(buffer_frames, AUDCLNT_BUFFERFLAGS_SILENT);
            if (FAILED(result)) {
                report_initialization_failure(
                    describe_hresult("IAudioRenderClient::ReleaseBuffer(initial silence)", result));
                cleanup();
                return;
            }

            const auto samples_count =
                static_cast<std::size_t>(buffer_frames) * static_cast<std::size_t>(channel_count);
            planar_storage.resize(samples_count);
            output_channel_pointers.resize(channel_count);
            output_channel_views.resize(channel_count);
            for (std::uint32_t channel = 0; channel < channel_count; ++channel) {
                output_channel_pointers[channel] =
                    planar_storage.data() + static_cast<std::size_t>(channel) * buffer_frames;
                output_channel_views[channel] = output_channel_pointers[channel];
            }

            AudioDeviceConfig negotiated = requested;
            negotiated.sample_rate = static_cast<double>(active_format->nSamplesPerSec);
            negotiated.block_size = buffer_frames;
            negotiated.input_channels = 0U;
            negotiated.output_channels = channel_count;
            report_initialization_success(negotiated);

            bool cancelled_before_start = false;
            {
                std::unique_lock lock(mutex);
                condition.wait(lock, [this] { return start_requested || stop_requested; });
                cancelled_before_start = stop_requested;
                if (cancelled_before_start) {
                    start_completed = true;
                    start_succeeded = false;
                    start_error = "WASAPI start was cancelled before the stream started.";
                }
            }
            if (cancelled_before_start) {
                condition.notify_all();
                cleanup();
                return;
            }

            mmcss_handle = AvSetMmThreadCharacteristicsW(L"Pro Audio", &mmcss_task_index);
            if (mmcss_handle != nullptr) (void)AvSetMmThreadPriority(mmcss_handle, AVRT_PRIORITY_HIGH);

            result = audio_client->Start();
            report_start_result(result);
            if (FAILED(result)) {
                cleanup();
                return;
            }
            client_started = true;

            const RenderContext render_context{
                audio_client.Get(),
                render_client.Get(),
                local_stop_event,
                local_render_event,
                buffer_frames,
                active_format,
                pcm_format,
                channel_count,
                &output_channel_pointers,
                &output_channel_views};
            render_loop(render_context);

            cleanup();
        } catch (const std::exception& exception) {
            report_worker_exception(std::string("WASAPI worker exception: ") + exception.what());
            cleanup();
        } catch (...) {
            report_worker_exception("WASAPI worker raised a non-standard exception.");
            cleanup();
        }
    }

private:
    DWORD mmcss_task_index{0U};
};

WasapiRenderBackend::WasapiRenderBackend(std::wstring endpoint_id)
    : impl_(std::make_unique<Impl>(std::move(endpoint_id))) {}

WasapiRenderBackend::~WasapiRenderBackend() { shutdown(); }

Result<std::vector<WasapiDeviceInfo>> WasapiRenderBackend::enumerate_output_devices() {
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

    ComPtr<IMMDeviceCollection> collection;
    result = enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection);
    if (FAILED(result)) {
        return Result<std::vector<WasapiDeviceInfo>>::failure(
            ErrorCode::Backend, describe_hresult("IMMDeviceEnumerator::EnumAudioEndpoints", result));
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
        if (FAILED(collection->Item(index, &device))) continue;

        LPWSTR raw_id = nullptr;
        const HRESULT id_result = device->GetId(&raw_id);
        std::unique_ptr<wchar_t, TaskMemStringDeleter> owned_id(raw_id);
        if (FAILED(id_result) || !owned_id) continue;

        std::wstring id(owned_id.get());
        devices.push_back(WasapiDeviceInfo{id, device_friendly_name(device.Get(), id), id == default_id});
    }

    return Result<std::vector<WasapiDeviceInfo>>::success(std::move(devices));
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

} // namespace vmsound::audio

#endif // _WIN32
