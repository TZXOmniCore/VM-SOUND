#ifdef _WIN32

#include "platform/windows/wasapi_render_backend.hpp"

#include "audio/pcm_conversion.hpp"

#include <Windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <propvarutil.h>
#include <propsys.h>
#include <wrl/client.h>

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <iomanip>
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
    stream << operation << " failed (HRESULT=0x"
           << std::hex << std::uppercase
           << static_cast<unsigned long>(result) << ").";
    return stream.str();
}

struct ComApartment final {
    HRESULT result{CoInitializeEx(nullptr, COINIT_MULTITHREADED)};
    bool must_uninitialize{SUCCEEDED(result)};

    ~ComApartment() {
        if (must_uninitialize) {
            CoUninitialize();
        }
    }
};

struct TaskMemDeleter {
    void operator()(WAVEFORMATEX* value) const noexcept {
        CoTaskMemFree(value);
    }
};

[[nodiscard]] std::size_t wave_format_size(const WAVEFORMATEX* format) noexcept {
    if (format == nullptr) {
        return 0U;
    }
    return sizeof(WAVEFORMATEX) + static_cast<std::size_t>(format->cbSize);
}

[[nodiscard]] bool decode_wave_format(
    const WAVEFORMATEX* format,
    PcmSampleFormat& pcm,
    std::uint32_t& channel_count) noexcept {

    if (format == nullptr || format->nChannels == 0U || format->nSamplesPerSec == 0U) {
        return false;
    }

    channel_count = format->nChannels;
    WORD tag = format->wFormatTag;
    WORD bits = format->wBitsPerSample;

    if (format->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        if (format->cbSize < (sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))) {
            return false;
        }

        const auto* extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(format);
        if (extensible->Samples.wValidBitsPerSample != format->wBitsPerSample) {
            // Valid-bit/container-bit packing is intentionally not guessed.
            return false;
        }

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

    const auto expected_block_align =
        static_cast<std::uint32_t>(format->nChannels) * pcm.bytes_per_sample;
    return format->nBlockAlign == expected_block_align;
}

[[nodiscard]] std::wstring device_friendly_name(IMMDevice* device, const std::wstring& fallback) {
    ComPtr<IPropertyStore> properties;
    if (FAILED(device->OpenPropertyStore(STGM_READ, &properties))) {
        return fallback;
    }

    PROPVARIANT value;
    PropVariantInit(&value);
    std::wstring name = fallback;

    if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &value)) &&
        value.vt == VT_LPWSTR && value.pwszVal != nullptr) {
        name = value.pwszVal;
    }

    PropVariantClear(&value);
    return name;
}

[[nodiscard]] std::wstring default_render_device_id(IMMDeviceEnumerator* enumerator) {
    ComPtr<IMMDevice> device;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device))) {
        return {};
    }

    LPWSTR raw_id = nullptr;
    if (FAILED(device->GetId(&raw_id)) || raw_id == nullptr) {
        return {};
    }

    std::wstring id(raw_id);
    CoTaskMemFree(raw_id);
    return id;
}

} // namespace

struct WasapiRenderBackend::Impl final {
    explicit Impl(std::wstring id) : endpoint_id(std::move(id)) {}

    std::wstring endpoint_id;
    AudioDeviceConfig requested{};
    AudioDeviceConfig actual{};
    AudioCallback callback{nullptr};
    void* callback_user_data{nullptr};

    mutable std::mutex mutex;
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

    HANDLE render_event{nullptr};
    HANDLE stop_event{nullptr};

    [[nodiscard]] Result<void> initialize_backend(
        const AudioDeviceConfig& config,
        AudioCallback audio_callback,
        void* user_data) {

        if (!config.is_valid()) {
            return Result<void>::failure(ErrorCode::InvalidArgument, "Invalid WASAPI configuration.");
        }
        if (config.input_channels != 0U) {
            return Result<void>::failure(
                ErrorCode::InvalidArgument,
                "The initial WASAPI renderer is output-only; set input_channels to zero."
            );
        }
        if (config.output_channels == 0U || config.output_channels > 64U) {
            return Result<void>::failure(ErrorCode::InvalidArgument, "WASAPI output channel count is invalid.");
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
            render_event = nullptr;
            stop_event = nullptr;
        }

        try {
            worker = std::thread([this] { run_worker(); });
        } catch (const std::exception& exception) {
            return Result<void>::failure(
                ErrorCode::Backend,
                std::string("Unable to create WASAPI worker thread: ") + exception.what()
            );
        }

        std::unique_lock lock(mutex);
        condition.wait(lock, [this] { return initialization_completed; });
        if (!initialization_succeeded) {
            const auto message = initialization_error;
            lock.unlock();
            if (worker.joinable()) {
                worker.join();
            }
            return Result<void>::failure(ErrorCode::Backend, message);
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
        condition.wait(lock, [this] { return start_completed; });

        if (!start_succeeded) {
            return Result<void>::failure(ErrorCode::Backend, start_error);
        }
        return Result<void>::success();
    }

    [[nodiscard]] Result<void> stop_backend() {
        HANDLE wake_event = nullptr;
        {
            std::scoped_lock lock(mutex);
            if (!worker.joinable()) {
                return Result<void>::success();
            }
            stop_requested = true;
            wake_event = stop_event;
            condition.notify_all();
        }

        if (wake_event != nullptr) {
            SetEvent(wake_event);
        }

        if (worker.joinable() && worker.get_id() != std::this_thread::get_id()) {
            worker.join();
        }

        std::scoped_lock lock(mutex);
        if (!runtime_error.empty()) {
            return Result<void>::failure(ErrorCode::Backend, runtime_error);
        }
        return Result<void>::success();
    }

    void shutdown_backend() noexcept {
        (void)stop_backend();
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
            if (FAILED(result)) {
                start_error = describe_hresult("IAudioClient::Start", result);
            }
        }
        condition.notify_all();
    }

    void report_runtime_failure(const std::string& message) {
        std::scoped_lock lock(mutex);
        if (runtime_error.empty()) {
            runtime_error = message;
        }
    }

    [[nodiscard]] bool should_stop() {
        std::scoped_lock lock(mutex);
        return stop_requested;
    }

    void close_worker_events(HANDLE local_render_event, HANDLE local_stop_event) noexcept {
        {
            std::scoped_lock lock(mutex);
            if (render_event == local_render_event) {
                render_event = nullptr;
            }
            if (stop_event == local_stop_event) {
                stop_event = nullptr;
            }
        }

        if (local_render_event != nullptr) {
            CloseHandle(local_render_event);
        }
        if (local_stop_event != nullptr) {
            CloseHandle(local_stop_event);
        }
    }

    void run_worker() noexcept {
        ComApartment apartment;
        if (FAILED(apartment.result)) {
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

        auto cleanup = [&] {
            if (client_started && audio_client) {
                const HRESULT stop_result = audio_client->Stop();
                if (FAILED(stop_result)) {
                    report_runtime_failure(describe_hresult("IAudioClient::Stop", stop_result));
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
                __uuidof(MMDeviceEnumerator),
                nullptr,
                CLSCTX_ALL,
                IID_PPV_ARGS(&enumerator)
            );
            if (FAILED(result)) {
                report_initialization_failure(describe_hresult("CoCreateInstance(MMDeviceEnumerator)", result));
                cleanup();
                return;
            }

            if (endpoint_id.empty()) {
                result = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
            } else {
                result = enumerator->GetDevice(endpoint_id.c_str(), &device);
            }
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
            if (FAILED(result) || raw_mix_format == nullptr) {
                report_initialization_failure(describe_hresult("IAudioClient::GetMixFormat", result));
                cleanup();
                return;
            }
            std::unique_ptr<WAVEFORMATEX, TaskMemDeleter> mix_format(raw_mix_format);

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
                    AUDCLNT_SHAREMODE_SHARED,
                    &desired.Format,
                    &raw_closest_match
                );
            }
            std::unique_ptr<WAVEFORMATEX, TaskMemDeleter> closest_match(raw_closest_match);

            const WAVEFORMATEX* selected_format = mix_format.get();
            if (support_result == S_OK) {
                selected_format = &desired.Format;
            } else if (support_result == S_FALSE && closest_match) {
                selected_format = closest_match.get();
            }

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
                    "The selected WASAPI endpoint format is not supported. Supported formats: Float32, PCM16, PCM24, PCM32."
                );
                cleanup();
                return;
            }
            if (channel_count != requested.output_channels) {
                report_initialization_failure(
                    "WASAPI selected a different channel count than requested; explicit channel mapping is not implemented."
                );
                cleanup();
                return;
            }

            local_render_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            local_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (local_render_event == nullptr || local_stop_event == nullptr) {
                const auto error = GetLastError();
                report_initialization_failure(
                    "Unable to create WASAPI event handles. Win32 error: " + std::to_string(error)
                );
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
                0,
                0,
                active_format,
                nullptr
            );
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

            const auto samples_count =
                static_cast<std::size_t>(buffer_frames) * static_cast<std::size_t>(channel_count);
            planar_storage.resize(samples_count);
            output_channel_pointers.resize(channel_count);
            for (std::uint32_t channel = 0; channel < channel_count; ++channel) {
                output_channel_pointers[channel] =
                    planar_storage.data() + static_cast<std::size_t>(channel) * buffer_frames;
            }

            AudioDeviceConfig negotiated = requested;
            negotiated.sample_rate = static_cast<double>(active_format->nSamplesPerSec);
            negotiated.block_size = buffer_frames;
            negotiated.input_channels = 0U;
            negotiated.output_channels = channel_count;
            pcm_sample_format = pcm_format;

            report_initialization_success(negotiated);

            {
                std::unique_lock lock(mutex);
                condition.wait(lock, [this] { return start_requested || stop_requested; });
                if (stop_requested) {
                    start_completed = true;
                    start_succeeded = false;
                    start_error = "WASAPI start was cancelled before the stream started.";
                    condition.notify_all();
                    lock.unlock();
                    cleanup();
                    return;
                }
            }

            mmcss_handle = AvSetMmThreadCharacteristicsW(L"Pro Audio", &mmcss_task_index);
            if (mmcss_handle != nullptr) {
                (void)AvSetMmThreadPriority(mmcss_handle, AVRT_PRIORITY_HIGH);
            }

            result = audio_client->Start();
            report_start_result(result);
            if (FAILED(result)) {
                cleanup();
                return;
            }
            client_started = true;

            HANDLE wait_handles[2] = {local_stop_event, local_render_event};
            bool keep_running = true;
            while (keep_running) {
                const DWORD wait_result = WaitForMultipleObjects(2U, wait_handles, FALSE, INFINITE);
                if (wait_result == WAIT_OBJECT_0) {
                    break;
                }
                if (wait_result == WAIT_FAILED) {
                    report_runtime_failure(
                        "WASAPI event wait failed. Win32 error: " + std::to_string(GetLastError())
                    );
                    break;
                }
                if (wait_result != WAIT_OBJECT_0 + 1U) {
                    report_runtime_failure("WASAPI event wait returned an unexpected result.");
                    break;
                }

                UINT32 padding = 0U;
                result = audio_client->GetCurrentPadding(&padding);
                if (FAILED(result)) {
                    report_runtime_failure(describe_hresult("IAudioClient::GetCurrentPadding", result));
                    break;
                }
                if (padding > buffer_frames) {
                    report_runtime_failure("WASAPI reported padding larger than the endpoint buffer.");
                    break;
                }

                const UINT32 frames_available = buffer_frames - padding;
                if (frames_available == 0U) {
                    continue;
                }

                BYTE* render_data = nullptr;
                result = render_client->GetBuffer(frames_available, &render_data);
                if (FAILED(result) || render_data == nullptr) {
                    report_runtime_failure(describe_hresult("IAudioRenderClient::GetBuffer", result));
                    break;
                }

                for (std::uint32_t channel = 0; channel < channel_count; ++channel) {
                    std::fill_n(output_channel_pointers[channel], frames_available, 0.0F);
                }

                if (callback != nullptr) {
                    const AudioCallbackData callback_data{
                        nullptr,
                        output_channel_pointers.data(),
                        0U,
                        channel_count,
                        frames_available
                    };
                    callback(callback_user_data, callback_data);
                }

                const auto render_capacity =
                    static_cast<std::size_t>(frames_available) * active_format->nBlockAlign;
                const bool converted = convert_planar_float_to_interleaved(
                    const_cast<const float* const*>(output_channel_pointers.data()),
                    channel_count,
                    frames_available,
                    pcm_sample_format,
                    reinterpret_cast<std::byte*>(render_data),
                    render_capacity
                );

                const DWORD release_flags = converted ? 0U : AUDCLNT_BUFFERFLAGS_SILENT;
                const HRESULT release_result = render_client->ReleaseBuffer(frames_available, release_flags);
                if (FAILED(release_result)) {
                    report_runtime_failure(describe_hresult("IAudioRenderClient::ReleaseBuffer", release_result));
                    break;
                }
                if (!converted) {
                    report_runtime_failure("WASAPI PCM conversion rejected the negotiated render format.");
                    break;
                }
            }

            cleanup();
        } catch (const std::exception& exception) {
            bool initialization_was_reported = false;
            {
                std::scoped_lock lock(mutex);
                initialization_was_reported = initialization_completed;
            }
            if (!initialization_was_reported) {
                report_initialization_failure(
                    std::string("WASAPI initialization exception: ") + exception.what()
                );
            } else {
                report_runtime_failure(std::string("WASAPI worker exception: ") + exception.what());
                cleanup();
            }
        } catch (...) {
            bool initialization_was_reported = false;
            {
                std::scoped_lock lock(mutex);
                initialization_was_reported = initialization_completed;
            }
            if (!initialization_was_reported) {
                report_initialization_failure("WASAPI initialization raised a non-standard exception.");
            } else {
                report_runtime_failure("WASAPI worker raised a non-standard exception.");
                cleanup();
            }
        }
    }

private:
    PcmSampleFormat pcm_sample_format{};
    DWORD mmcss_task_index{0U};
};

WasapiRenderBackend::WasapiRenderBackend(std::wstring endpoint_id)
    : impl_(std::make_unique<Impl>(std::move(endpoint_id))) {}

WasapiRenderBackend::~WasapiRenderBackend() {
    shutdown();
}

Result<std::vector<WasapiDeviceInfo>> WasapiRenderBackend::enumerate_output_devices() {
    ComApartment apartment;
    if (FAILED(apartment.result)) {
        return Result<std::vector<WasapiDeviceInfo>>::failure(
            ErrorCode::Backend,
            describe_hresult("CoInitializeEx", apartment.result)
        );
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT result = CoCreateInstance(
        __uuidof(MMDeviceEnumerator),
        nullptr,
        CLSCTX_ALL,
        IID_PPV_ARGS(&enumerator)
    );
    if (FAILED(result)) {
        return Result<std::vector<WasapiDeviceInfo>>::failure(
            ErrorCode::Backend,
            describe_hresult("CoCreateInstance(MMDeviceEnumerator)", result)
        );
    }

    ComPtr<IMMDeviceCollection> collection;
    result = enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection);
    if (FAILED(result)) {
        return Result<std::vector<WasapiDeviceInfo>>::failure(
            ErrorCode::Backend,
            describe_hresult("IMMDeviceEnumerator::EnumAudioEndpoints", result)
        );
    }

    const auto default_id = default_render_device_id(enumerator.Get());
    UINT count = 0U;
    result = collection->GetCount(&count);
    if (FAILED(result)) {
        return Result<std::vector<WasapiDeviceInfo>>::failure(
            ErrorCode::Backend,
            describe_hresult("IMMDeviceCollection::GetCount", result)
        );
    }

    std::vector<WasapiDeviceInfo> devices;
    devices.reserve(count);
    for (UINT index = 0U; index < count; ++index) {
        ComPtr<IMMDevice> device;
        result = collection->Item(index, &device);
        if (FAILED(result)) {
            continue;
        }

        LPWSTR raw_id = nullptr;
        result = device->GetId(&raw_id);
        if (FAILED(result) || raw_id == nullptr) {
            continue;
        }

        std::wstring id(raw_id);
        CoTaskMemFree(raw_id);

        devices.push_back(WasapiDeviceInfo{
            id,
            device_friendly_name(device.Get(), id),
            id == default_id
        });
    }

    return Result<std::vector<WasapiDeviceInfo>>::success(std::move(devices));
}

Result<void> WasapiRenderBackend::initialize(
    const AudioDeviceConfig& config,
    AudioCallback callback,
    void* user_data) {
    return impl_->initialize_backend(config, callback, user_data);
}

Result<void> WasapiRenderBackend::start() {
    return impl_->start_backend();
}

AudioDeviceConfig WasapiRenderBackend::negotiated_config(
    const AudioDeviceConfig& requested) const noexcept {
    return impl_->actual.sample_rate > 0.0 ? impl_->actual : requested;
}

Result<void> WasapiRenderBackend::stop() {
    return impl_->stop_backend();
}

void WasapiRenderBackend::shutdown() noexcept {
    impl_->shutdown_backend();
}

} // namespace vmsound::audio

#endif // _WIN32
