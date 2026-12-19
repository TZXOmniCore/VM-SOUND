#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "app/audio_application.hpp"
#include "audio/stereo_compressor.hpp"
#include "platform/windows/wasapi_render_backend.hpp"
#include "projects/project_codec.hpp"
#include "projects/project_store.hpp"

#include <cwctype>
#include <Windows.h>
#include <commdlg.h>
#include <ShlObj.h>
#include <WebView2.h>
#include <wrl.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <ctime>
#include <cwchar>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

namespace {

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using Json = nlohmann::json;

constexpr wchar_t kWindowClass[] = L"VMSoundBetaWindow";
constexpr wchar_t kWindowTitle[] = L"VM SOUND — 0.1.5";
constexpr wchar_t kVirtualHost[] = L"vmsound.local";
constexpr UINT kWindowMinWidth = 1120U;
constexpr UINT kWindowMinHeight = 640U;

[[nodiscard]] std::wstring utf8_to_wide(std::string_view input) {
    if (input.empty()) return {};
    const int required = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, input.data(),
        static_cast<int>(input.size()), nullptr, 0);
    if (required <= 0) return {};
    std::wstring result(static_cast<std::size_t>(required), L'\0');
    if (MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, input.data(),
            static_cast<int>(input.size()), result.data(), required) != required) {
        return {};
    }
    return result;
}

[[nodiscard]] std::string wide_to_utf8(std::wstring_view input) {
    if (input.empty()) return {};
    const int required = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, input.data(),
        static_cast<int>(input.size()), nullptr, 0, nullptr, nullptr);
    if (required <= 0) return {};
    std::string result(static_cast<std::size_t>(required), '\0');
    if (WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, input.data(),
            static_cast<int>(input.size()), result.data(), required,
            nullptr, nullptr) != required) {
        return {};
    }
    return result;
}

[[nodiscard]] std::filesystem::path local_app_data_path() {
    PWSTR raw_path = nullptr;
    const HRESULT result = SHGetKnownFolderPath(
        FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &raw_path);
    if (FAILED(result) || raw_path == nullptr) {
        if (raw_path != nullptr) CoTaskMemFree(raw_path);
        throw std::runtime_error("Não foi possível localizar a pasta LocalAppData do Windows.");
    }
    std::filesystem::path path(raw_path);
    CoTaskMemFree(raw_path);
    return path;
}

[[nodiscard]] std::string make_project_id() {
    static std::atomic<std::uint64_t> sequence{1U};
    return "vmsound-beta-" + std::to_string(
        static_cast<std::uint64_t>(GetTickCount64())) + "-" +
        std::to_string(sequence.fetch_add(1U, std::memory_order_relaxed));
}

[[nodiscard]] std::wstring choose_project_file(bool save_dialog) {
    std::array<wchar_t, 32768U> filename{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = nullptr;
    if (save_dialog) {
        dialog.lpstrFilter =
            L"Projeto VM SOUND (*.vmsproj)\\0*.vmsproj\\0"
            L"Todos os arquivos (*.*)\\0*.*\\0"
            L"\\0";
    } else {
        dialog.lpstrFilter =
            L"Projetos VM SOUND (*.vmsproj;*.json)\\0*.vmsproj;*.json\\0"
            L"Áudio suportado (*.wav;*.mp3;*.flac;*.aif;*.aiff;*.m4a;*.mp4;*.aac;*.wma;*.asf;*.ogg;*.oga;*.opus;*.caf)\\0"
            L"*.wav;*.mp3;*.flac;*.aif;*.aiff;*.aifc;*.m4a;*.mp4;*.aac;*.wma;*.asf;*.ogg;*.oga;*.opus;*.caf\\0"
            L"Todos os arquivos (*.*)\\0*.*\\0"
            L"\\0";
    }
    dialog.lpstrFile = filename.data();
    dialog.nMaxFile = static_cast<DWORD>(filename.size());
    dialog.lpstrDefExt = L"vmsproj";
    dialog.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
        (save_dialog
            ? OFN_OVERWRITEPROMPT
            : OFN_FILEMUSTEXIST | OFN_HIDEREADONLY);
    const BOOL accepted = save_dialog
        ? GetSaveFileNameW(&dialog)
        : GetOpenFileNameW(&dialog);
    return accepted != FALSE ? std::wstring(filename.data()) : std::wstring{};
}

[[nodiscard]] std::wstring choose_audio_file() {
    std::array<wchar_t, 32768U> filename{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.lpstrFilter =
        L"Áudio suportado (*.wav;*.mp3;*.flac;*.aif;*.aiff;*.aifc;*.m4a;*.mp4;*.aac;*.wma;*.asf;*.ogg;*.oga;*.opus;*.caf)\\0"
        L"*.wav;*.mp3;*.flac;*.aif;*.aiff;*.aifc;*.m4a;*.mp4;*.aac;*.wma;*.asf;*.ogg;*.oga;*.opus;*.caf\\0"
        L"WAV (*.wav)\\0*.wav\\0"
        L"MP3 (*.mp3)\\0*.mp3\\0"
        L"FLAC (*.flac)\\0*.flac\\0"
        L"Todos os arquivos (*.*)\\0*.*\\0"
        L"\\0";
    dialog.lpstrFile = filename.data();
    dialog.nMaxFile = static_cast<DWORD>(filename.size());
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST |
        OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    return GetOpenFileNameW(&dialog) != FALSE
        ? std::wstring(filename.data())
        : std::wstring{};
}

[[nodiscard]] std::wstring choose_export_file() {
    std::array<wchar_t, 32768U> filename{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.lpstrFilter =
        L"Áudio WAV estéreo (*.wav)\0*.wav\0Todos os arquivos (*.*)\0*.*\0\0";
    dialog.lpstrFile = filename.data();
    dialog.nMaxFile = static_cast<DWORD>(filename.size());
    dialog.lpstrDefExt = L"wav";
    dialog.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
        OFN_OVERWRITEPROMPT;
    return GetSaveFileNameW(&dialog) != FALSE
        ? std::wstring(filename.data())
        : std::wstring{};
}

[[nodiscard]] std::string error_message(const auto& result) {
    return result.error().message;
}

void require_success(const auto& result) {
    if (!result) throw std::runtime_error(error_message(result));
}

[[nodiscard]] std::filesystem::path beta_default_project_path() {
    return local_app_data_path() / L"VM SOUND" / L"Projects" /
        L"VM SOUND 0.1.5.vmsproj";
}

[[nodiscard]] vmsound::projects::ProjectDocument make_empty_project() {
    vmsound::projects::ProjectDocument document;
    document.id = make_project_id();
    document.name = "VM SOUND 0.1.5";
    document.settings.sample_rate = 48000U;
    document.settings.tempo_bpm = 120.0;
    vmsound::projects::TrackDefinition track;
    track.id = "track-1";
    track.name = "Faixa 1";
    document.tracks.push_back(std::move(track));
    return document;
}

class VMStandaloneApp final {
public:
    explicit VMStandaloneApp(HINSTANCE instance) : instance_(instance) {}

    [[nodiscard]] bool initialize() {
        try {
            project_path_ = beta_default_project_path();
            std::error_code error;
            std::filesystem::create_directories(project_path_.parent_path(), error);
            if (error) throw std::runtime_error(
                "Não foi possível criar a pasta de projetos: " + error.message());

            if (!std::filesystem::exists(project_path_)) {
                const auto created = vmsound::projects::ProjectStore::save(
                    project_path_, make_empty_project());
                require_success(created);
            }

            auto capture_devices =
                vmsound::audio::WasapiRenderBackend::enumerate_capture_devices();
            std::wstring capture_endpoint;
            if (capture_devices && !capture_devices.value().empty()) {
                const auto& devices = capture_devices.value();
                const auto selected = std::find_if(
                    devices.begin(), devices.end(),
                    [](const auto& device) { return device.is_default; });
                capture_endpoint = selected != devices.end()
                    ? selected->id
                    : devices.front().id;
                capture_available_ = true;
            }

            configured_audio_ = {
                48000.0, 512U, capture_available_ ? 1U : 0U, 2U
            };
            auto created = vmsound::app::AudioApplication::create_default_for_project(
                project_path_,
                configured_audio_,
                {},
                {},
                vmsound::projects::ProjectMediaAssetLoader::default_max_total_decoded_bytes,
                std::move(capture_endpoint));
            require_success(created);
            application_ = std::move(created).value();

            webview_user_data_path_ =
                local_app_data_path() / L"VM SOUND" / L"WebView2";
            std::filesystem::create_directories(
                webview_user_data_path_, error);
            if (error) throw std::runtime_error(
                "Não foi possível criar o perfil do WebView2: " + error.message());

            WNDCLASSEXW window_class{};
            window_class.cbSize = sizeof(window_class);
            window_class.style = CS_HREDRAW | CS_VREDRAW;
            window_class.lpfnWndProc = &VMStandaloneApp::window_proc;
            window_class.hInstance = instance_;
            window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
            window_class.lpszClassName = kWindowClass;
            window_class.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
            window_class.hIconSm = LoadIconW(nullptr, IDI_APPLICATION);
            if (RegisterClassExW(&window_class) == 0 &&
                GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
                throw std::runtime_error("Não foi possível registrar a janela nativa do VM SOUND.");
            }

            window_ = CreateWindowExW(
                0U, kWindowClass, kWindowTitle,
                WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                CW_USEDEFAULT, CW_USEDEFAULT, 1500, 940,
                nullptr, nullptr, instance_, this);
            if (window_ == nullptr) {
                throw std::runtime_error("Não foi possível criar a janela do VM SOUND.");
            }
            ShowWindow(window_, SW_SHOW);
            UpdateWindow(window_);

            const auto ui_path = executable_directory() / L"ui";
            const auto ui_directory = std::filesystem::weakly_canonical(ui_path);
            if (!std::filesystem::is_directory(ui_directory)) {
                throw std::runtime_error(
                    "A pasta ui não foi encontrada ao lado do executável: " +
                    wide_to_utf8(ui_directory.native()));
            }

            const HRESULT webview_result = CreateCoreWebView2EnvironmentWithOptions(
                nullptr,
                webview_user_data_path_.c_str(),
                nullptr,
                Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                    [this, ui_directory](HRESULT result, ICoreWebView2Environment* environment)
                        -> HRESULT {
                        if (FAILED(result) || environment == nullptr) {
                            show_error(
                                "O WebView2 Runtime não está disponível. Instale o Microsoft Edge WebView2 Runtime e abra novamente o VM SOUND Beta.");
                            return S_OK;
                        }
                        environment_ = environment;
                        const HRESULT controller_result = environment_->CreateCoreWebView2Controller(
                            window_,
                            Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                                [this, ui_directory](HRESULT create_result,
                                    ICoreWebView2Controller* controller) -> HRESULT {
                                    if (FAILED(create_result) || controller == nullptr) {
                                        show_error("Não foi possível iniciar o painel WebView2.");
                                        return S_OK;
                                    }
                                    controller_ = controller;
                                    controller_->get_CoreWebView2(&webview_);
                                    if (!webview_) {
                                        show_error("O WebView2 não retornou a interface de navegação.");
                                        return S_OK;
                                    }
                                    RECT bounds{};
                                    GetClientRect(window_, &bounds);
                                    controller_->put_Bounds(bounds);
                                    controller_->put_IsVisible(TRUE);

                                    ComPtr<ICoreWebView2_3> webview3;
                                    const HRESULT query_webview3 = webview_.As(&webview3);
                                    if (FAILED(query_webview3) || !webview3) {
                                        show_error("A versão do WebView2 Runtime não oferece o mapeamento de arquivos locais necessário. Atualize o Microsoft Edge WebView2 Runtime.");
                                        return S_OK;
                                    }
                                    const HRESULT mapping = webview3->SetVirtualHostNameToFolderMapping(
                                        kVirtualHost,
                                        ui_directory.c_str(),
                                        COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS);
                                    if (FAILED(mapping)) {
                                        show_error("Não foi possível conectar a pasta ui ao WebView2. HRESULT: " +
                                            std::to_string(static_cast<unsigned long>(mapping)));
                                        return S_OK;
                                    }

                                    webview_->add_WebMessageReceived(
                                        Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                            [this](ICoreWebView2*,
                                                ICoreWebView2WebMessageReceivedEventArgs* args)
                                                -> HRESULT {
                                                LPWSTR raw_message = nullptr;
                                                const HRESULT read_result =
                                                    args->TryGetWebMessageAsString(&raw_message);
                                                if (FAILED(read_result) || raw_message == nullptr) {
                                                    return S_OK;
                                                }
                                                const std::wstring message(raw_message);
                                                CoTaskMemFree(raw_message);
                                                handle_web_message(message);
                                                return S_OK;
                                            }).Get(),
                                        &message_token_);
                                    webview_->Navigate(L"https://vmsound.local/index.html");
                                    return S_OK;
                                }).Get());
                        return controller_result;
                    }).Get());
            if (FAILED(webview_result)) {
                show_error("A inicialização do WebView2 falhou. Instale o WebView2 Runtime.");
            }
            return true;
        } catch (const std::exception& exception) {
            show_error(exception.what());
            return false;
        }
    }

    [[nodiscard]] int run() {
        MSG message{};
        while (GetMessageW(&message, nullptr, 0U, 0U) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (application_) (void)application_->stop();
        return static_cast<int>(message.wParam);
    }

private:
    [[nodiscard]] static std::filesystem::path executable_directory() {
        std::wstring buffer(32768U, L'\0');
        const DWORD length = GetModuleFileNameW(
            nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0U || length >= buffer.size()) {
            throw std::runtime_error("Não foi possível localizar a pasta do executável.");
        }
        buffer.resize(length);
        return std::filesystem::path(buffer).parent_path();
    }

    static LRESULT CALLBACK window_proc(
        HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
        VMStandaloneApp* self = reinterpret_cast<VMStandaloneApp*>(
            GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
            self = static_cast<VMStandaloneApp*>(create->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA,
                reinterpret_cast<LONG_PTR>(self));
            self->window_ = window;
        }
        if (self == nullptr) return DefWindowProcW(window, message, wparam, lparam);
        switch (message) {
        case WM_SIZE:
            if (self->controller_) {
                RECT bounds{};
                GetClientRect(window, &bounds);
                self->controller_->put_Bounds(bounds);
            }
            return 0;
        case WM_GETMINMAXINFO: {
            auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
            limits->ptMinTrackSize.x = static_cast<LONG>(kWindowMinWidth);
            limits->ptMinTrackSize.y = static_cast<LONG>(kWindowMinHeight);
            return 0;
        }
        case WM_CLOSE:
            self->request_close();
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(window, message, wparam, lparam);
        }
    }

    void show_error(const std::string& message) const {
        const auto wide = utf8_to_wide(message);
        MessageBoxW(window_, wide.c_str(), kWindowTitle,
            MB_OK | MB_ICONERROR | MB_TASKMODAL);
    }

    void request_close() noexcept {
        try {
            if (application_ && application_->is_recording()) {
                const int decision = MessageBoxW(
                    window_,
                    L"Existe uma gravação em andamento. Ao fechar, o VM SOUND vai finalizar o WAV e inserir o take na timeline do projeto. Deseja continuar?",
                    kWindowTitle,
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2 | MB_TASKMODAL);
                if (decision != IDYES) return;

                const std::string region_id =
                    allocate_unique_region_id("recording-", recording_sequence_);
                const auto finalized = application_->stop_audio_recording_to_track(
                    recording_track_, region_id, recording_start_frame_);
                if (!finalized) {
                    std::string message =
                        "A gravação foi encerrada, mas não pôde ser inserida no projeto: " +
                        finalized.error().message;
                    if (!recording_path_.empty()) {
                        message += "\\nO WAV finalizado foi preservado em: " +
                            wide_to_utf8(recording_path_.native());
                    }
                    show_error(message);
                    return;
                }
                recording_path_.clear();
                recording_track_.clear();
            }

            if (application_) {
                const auto saved = application_->save_project();
                if (!saved) {
                    show_error("Não foi possível salvar o projeto antes de fechar: " +
                        saved.error().message +
                        ". O aplicativo continuará aberto para você tentar novamente.");
                    return;
                }
                const auto stopped = application_->stop();
                if (!stopped) {
                    show_error("O projeto foi salvo, mas o encerramento do motor de áudio informou: " +
                        stopped.error().message);
                }
            }
            DestroyWindow(window_);
        } catch (const std::exception& exception) {
            show_error(std::string("Não foi possível fechar o VM SOUND com segurança: ") +
                exception.what());
        } catch (...) {
            show_error("Não foi possível fechar o VM SOUND com segurança devido a um erro desconhecido.");
        }
    }

    void handle_web_message(const std::wstring& message) {
        Json request;
        Json response;
        try {
            request = Json::parse(wide_to_utf8(message));
            const auto id = request.value("id", std::uint64_t{0});
            response["id"] = id;
            const std::string command = request.value("command", std::string{});
            const Json args = request.value("args", Json::object());
            response["ok"] = true;
            response["data"] = dispatch(command, args);
        } catch (const std::exception& exception) {
            response["ok"] = false;
            response["error"] = exception.what();
            if (request.is_object()) response["id"] = request.value("id", std::uint64_t{0});
        } catch (...) {
            response["ok"] = false;
            response["error"] = "Erro nativo desconhecido.";
            if (request.is_object()) response["id"] = request.value("id", std::uint64_t{0});
        }
        if (webview_ != nullptr) {
            const auto payload = utf8_to_wide(response.dump());
            webview_->PostWebMessageAsJson(payload.c_str());
        }
    }

    [[nodiscard]] Json project_json() const {
        const auto snapshot = application_->project_snapshot();
        require_success(snapshot);
        const auto encoded = vmsound::projects::ProjectCodec::encode(snapshot.value());
        require_success(encoded);
        return Json::parse(encoded.value());
    }

    [[nodiscard]] Json project_state() {
        const auto document_result = application_->project_snapshot();
        require_success(document_result);
        const auto& document = document_result.value();
        const auto encoded = vmsound::projects::ProjectCodec::encode(document);
        require_success(encoded);

        Json tracks = Json::array();
        std::uint64_t duration = 0U;
        std::uint64_t live_position = 0U;
        for (const auto& track : document.tracks) {
            const auto position = application_->track_position_frames(track.id);
            const auto track_duration = application_->track_duration_frames(track.id);
            if (track_duration) duration = std::max(duration, *track_duration);
            if (position) live_position = std::max(live_position, *position);
            tracks.push_back({
                {"id", track.id},
                {"position_frames", position.value_or(0U)},
                {"duration_frames", track_duration.value_or(0U)},
                {"playback_state", static_cast<int>(
                    application_->track_playback_state(track.id).value_or(
                        vmsound::audio::TimelinePlaybackState::Stopped))},
                {"peak", application_->track_peak_level(track.id).value_or(0.0F)},
                {"rms", application_->track_rms_level(track.id).value_or(0.0F)}
            });
        }

        if (application_->audio_state() == vmsound::audio::AudioEngineState::Running) {
            playhead_frame_ = live_position;
        }

        return {
            {"project", Json::parse(encoded.value())},
            {"project_file", wide_to_utf8(project_path_.native())},
            {"audio_state", static_cast<int>(application_->audio_state())},
            {"capture_available", capture_available_},
            {"recording", application_->is_recording()},
            {"sample_rate", document.settings.sample_rate},
            {"position_frames",
                playhead_frame_},
            {"duration_frames", duration},
            {"master_peak", application_->master_peak_level().value_or(0.0F)},
            {"master_rms", application_->master_rms_level().value_or(0.0F)},
            {"input_peak", application_->input_peak_level(0U).value_or(0.0F)},
            {"input_rms", application_->input_rms_level(0U).value_or(0.0F)},
            {"tracks", std::move(tracks)}
        };
    }

    [[nodiscard]] Json meters_state() {
        const auto document_result = application_->project_snapshot();
        require_success(document_result);
        const auto& document = document_result.value();
        Json tracks = Json::array();
        std::uint64_t position = 0U;
        std::uint64_t duration = 0U;
        bool playing = false;
        for (const auto& track : document.tracks) {
            const auto state = application_->track_playback_state(track.id);
            const auto track_position = application_->track_position_frames(track.id).value_or(0U);
            const auto track_duration = application_->track_duration_frames(track.id).value_or(0U);
            position = std::max(position, track_position);
            playing = playing || state == vmsound::audio::TimelinePlaybackState::Playing;
            duration = std::max(duration, track_duration);
            tracks.push_back({
                {"id", track.id},
                {"position_frames", track_position},
                {"duration_frames", track_duration},
                {"playing", state == vmsound::audio::TimelinePlaybackState::Playing},
                {"peak", application_->track_peak_level(track.id).value_or(0.0F)},
                {"rms", application_->track_rms_level(track.id).value_or(0.0F)}
            });
        }
        if (application_->audio_state() == vmsound::audio::AudioEngineState::Running) {
            playhead_frame_ = position;
        } else {
            position = playhead_frame_;
        }
        return {
            {"audio_state", static_cast<int>(application_->audio_state())},
            {"capture_available", capture_available_},
            {"recording", application_->is_recording()},
            {"sample_rate", document.settings.sample_rate},
            {"position_frames", position},
            {"duration_frames", duration},
            {"playing", playing},
            {"master_peak", application_->master_peak_level().value_or(0.0F)},
            {"master_rms", application_->master_rms_level().value_or(0.0F)},
            {"input_peak", application_->input_peak_level(0U).value_or(0.0F)},
            {"input_rms", application_->input_rms_level(0U).value_or(0.0F)},
            {"tracks", std::move(tracks)}
        };
    }

    [[nodiscard]] Json dispatch(
        const std::string& command, const Json& args) {
        if (!application_) throw std::runtime_error("O motor do VM SOUND não foi inicializado.");

        if (command == "getProject") return project_state();
        if (command == "getMeters") return meters_state();
        if (command == "saveProject") {
            require_success(application_->save_project());
            return {{"saved", true}, {"path", wide_to_utf8(project_path_.native())}};
        }
        if (command == "syncSettings") {
            sync_project(args);
            return {{"project", project_json()}};
        }
        if (command == "addTrack") {
            add_track(args.value("name", std::string("Faixa nova")));
            return project_state();
        }
        if (command == "removeTrack") {
            const bool was_running = application_->audio_state() == vmsound::audio::AudioEngineState::Running;
            require_not_recording();
            if (was_running) {
                playhead_frame_ = current_playhead_frame();
                require_success(application_->stop());
            }
            require_success(application_->remove_track(args.value("track_id", std::string{})));
            require_success(application_->save_project());
            if (was_running) start_engine();
            return project_state();
        }
        if (command == "play") {
            if (application_->audio_state() == vmsound::audio::AudioEngineState::Running) {
                playhead_frame_ = current_playhead_frame();
            }
            start_engine();
            auto snapshot = application_->project_snapshot();
            require_success(snapshot);
            std::uint64_t project_duration = 0U;
            for (const auto& track : snapshot.value().tracks) {
                project_duration = std::max(
                    project_duration,
                    application_->track_duration_frames(track.id).value_or(0U));
            }
            if (project_duration == 0U) {
                throw std::runtime_error("O projeto não contém regiões de áudio para reproduzir.");
            }
            if (playhead_frame_ >= project_duration) playhead_frame_ = 0U;
            apply_playhead_to_tracks();

            bool started = false;
            for (const auto& track : snapshot.value().tracks) {
                const auto track_duration =
                    application_->track_duration_frames(track.id).value_or(0U);
                // A faixa que termina antes do cursor global deve permanecer
                // silenciosa; chamá-la em play() reiniciaria indevidamente do zero.
                if (track_duration == 0U || playhead_frame_ >= track_duration) continue;
                auto result = application_->play_track(track.id);
                if (result) started = true;
                else if (result.error().code != vmsound::core::ErrorCode::InvalidState) {
                    throw std::runtime_error(result.error().message);
                }
            }
            if (!started) {
                throw std::runtime_error("Nenhuma faixa possui áudio após a posição atual.");
            }
            return project_state();
        }
        if (command == "pause") {
            const auto snapshot = application_->project_snapshot();
            require_success(snapshot);
            for (const auto& track : snapshot.value().tracks) {
                const auto state = application_->track_playback_state(track.id);
                if (state == vmsound::audio::TimelinePlaybackState::Playing) {
                    require_success(application_->pause_track(track.id));
                }
            }
            return project_state();
        }
        if (command == "stop") {
            const auto snapshot = application_->project_snapshot();
            require_success(snapshot);
            for (const auto& track : snapshot.value().tracks) {
                require_success(application_->stop_track(track.id));
            }
            playhead_frame_ = 0U;
            return project_state();
        }
        if (command == "seek") {
            const double seconds = args.value("seconds", 0.0);
            if (!std::isfinite(seconds) || seconds < 0.0) {
                throw std::runtime_error("A posição solicitada é inválida.");
            }
            const auto snapshot = application_->project_snapshot();
            require_success(snapshot);
            const double requested_frame =
                seconds * static_cast<double>(snapshot.value().settings.sample_rate);
            if (!std::isfinite(requested_frame) ||
                requested_frame > static_cast<double>(
                    vmsound::audio::AudioTimelineTrackProcessor::maximum_timeline_frame)) {
                throw std::runtime_error("A posição solicitada excede o limite da timeline.");
            }
            std::uint64_t project_duration = 0U;
            for (const auto& track : snapshot.value().tracks) {
                project_duration = std::max(
                    project_duration,
                    application_->track_duration_frames(track.id).value_or(0U));
            }
            playhead_frame_ = std::min(
                static_cast<std::uint64_t>(requested_frame), project_duration);
            if (application_->audio_state() == vmsound::audio::AudioEngineState::Running) {
                apply_playhead_to_tracks();
            }
            return project_state();
        }
        if (command == "newProject") {
            const auto selected = choose_project_file(true);
            if (selected.empty()) return {{"cancelled", true}};
            playhead_frame_ = 0U;
            new_project(selected);
            return project_state();
        }
        if (command == "openProject") {
            const auto selected = choose_project_file(false);
            if (selected.empty()) return {{"cancelled", true}};
            playhead_frame_ = 0U;
            std::wstring selected_extension = std::filesystem::path(selected).extension().native();
            std::transform(
                selected_extension.begin(), selected_extension.end(), selected_extension.begin(),
                [](wchar_t value) { return static_cast<wchar_t>(std::towlower(value)); });
            if (selected_extension == L".vmsproj" || selected_extension == L".json") {
                open_project(selected);
            } else {
                // Opening a song should create/import media into the current
                // editable session; the audio file itself is never treated as
                // a VM SOUND project document.
                import_audio(selected, std::string{}, std::uint64_t{0U});
            }
            return project_state();
        }
        if (command == "importAudio") {
            const auto selected = choose_audio_file();
            if (selected.empty()) return {{"cancelled", true}};
            import_audio(selected, args.value("track_id", std::string{}),
                args.value("timeline_start_frame", std::uint64_t{0U}));
            return project_state();
        }
        if (command == "exportWav") {
            const auto selected = choose_export_file();
            if (selected.empty()) return {{"cancelled", true}};
            vmsound::exporting::WavExportOptions options;
            const auto format = args.value("format", std::string("pcm24"));
            if (format == "pcm16") {
                options.sample_format = vmsound::exporting::WavSampleFormat::Pcm16;
            } else if (format == "pcm32") {
                options.sample_format = vmsound::exporting::WavSampleFormat::Pcm32;
            } else if (format == "f32") {
                options.sample_format = vmsound::exporting::WavSampleFormat::Float32;
            } else {
                options.sample_format = vmsound::exporting::WavSampleFormat::Pcm24;
            }
            const auto exported = application_->export_project_wav(selected, options);
            require_success(exported);
            return {
                {"path", wide_to_utf8(exported.value().output_file.native())},
                {"frames", exported.value().frame_count},
                {"sample_rate", exported.value().sample_rate},
                {"data_bytes", exported.value().data_bytes}
            };
        }
        if (command == "startRecording") {
            const std::string track_id = args.value("track_id", std::string{});
            start_recording(track_id);
            return {{"recording", true}};
        }
        if (command == "stopRecording") {
            const std::string track_id = args.value("track_id", recording_track_);
            const auto frame = args.value("position_frame", recording_start_frame_);
            finish_recording(track_id, frame);
            return project_state();
        }
        if (command == "closeApp") {
            PostMessageW(window_, WM_CLOSE, 0U, 0L);
            return {{"closing", true}};
        }
        throw std::runtime_error("Comando nativo não reconhecido: " + command);
    }

    void require_not_recording() const {
        if (application_->is_recording()) {
            throw std::runtime_error("Finalize a gravação antes de alterar a estrutura do projeto.");
        }
    }

    [[nodiscard]] std::string allocate_unique_region_id(
        std::string_view prefix, std::uint64_t& sequence) {
        const auto snapshot = application_->project_snapshot();
        require_success(snapshot);
        for (std::uint32_t attempt = 0U; attempt < 100000U; ++attempt) {
            if (sequence == std::numeric_limits<std::uint64_t>::max()) {
                throw std::runtime_error("O contador de IDs de região atingiu o limite.");
            }
            const std::string candidate =
                std::string(prefix) + std::to_string(++sequence);
            const bool already_used = std::any_of(
                snapshot.value().tracks.begin(), snapshot.value().tracks.end(),
                [&candidate](const auto& track) {
                    return std::any_of(
                        track.regions.begin(), track.regions.end(),
                        [&candidate](const auto& region) {
                            return region.id == candidate;
                        });
                });
            if (!already_used) return candidate;
        }
        throw std::runtime_error("Não foi possível reservar um ID exclusivo para a região.");
    }

    [[nodiscard]] std::uint64_t current_playhead_frame() const {
        if (application_->audio_state() != vmsound::audio::AudioEngineState::Running) {
            return playhead_frame_;
        }
        const auto snapshot = application_->project_snapshot();
        require_success(snapshot);
        std::uint64_t position = 0U;
        for (const auto& track : snapshot.value().tracks) {
            position = std::max(
                position,
                application_->track_position_frames(track.id).value_or(0U));
        }
        return position;
    }

    void apply_playhead_to_tracks() {
        if (application_->audio_state() != vmsound::audio::AudioEngineState::Running) return;
        const auto snapshot = application_->project_snapshot();
        require_success(snapshot);
        for (const auto& track : snapshot.value().tracks) {
            const auto track_duration =
                application_->track_duration_frames(track.id).value_or(0U);
            if (track_duration == 0U) continue;
            require_success(application_->seek_track_to_frame(
                track.id, std::min(playhead_frame_, track_duration)));
        }
    }

    void start_engine() {
        if (application_->audio_state() == vmsound::audio::AudioEngineState::Running) return;
        const auto started = application_->start();
        require_success(started);
        try {
            apply_playhead_to_tracks();
        } catch (...) {
            (void)application_->stop();
            throw;
        }
    }

    void start_recording(const std::string& requested_track) {
        if (!capture_available_ || configured_audio_.input_channels == 0U) {
            throw std::runtime_error(
                "Nenhuma entrada de microfone foi detectada. Conecte uma entrada de áudio e reinicie o VM SOUND Beta.");
        }
        auto snapshot = application_->project_snapshot();
        require_success(snapshot);
        if (snapshot.value().tracks.empty()) {
            add_track("Gravação");
            snapshot = application_->project_snapshot();
            require_success(snapshot);
        }
        recording_track_ = requested_track;
        const bool exists = std::any_of(
            snapshot.value().tracks.begin(), snapshot.value().tracks.end(),
            [this](const auto& track) { return track.id == recording_track_; });
        if (!exists) recording_track_ = snapshot.value().tracks.front().id;
        playhead_frame_ = current_playhead_frame();
        // A timeline can record into empty space after the selected track's
        // last region; recording position is the global project playhead.
        recording_start_frame_ = playhead_frame_;

        start_engine();
        const auto monitor = application_->set_track_input_monitor(
            recording_track_, true, 0U, 0U);
        if (!monitor) throw std::runtime_error(monitor.error().message);

        const auto recordings = local_app_data_path() / L"VM SOUND" / L"Recordings";
        std::error_code error;
        std::filesystem::create_directories(recordings, error);
        if (error) throw std::runtime_error(
            "Não foi possível criar a pasta de gravações: " + error.message());

        const auto stamp = std::chrono::system_clock::to_time_t(
            std::chrono::system_clock::now());
        std::tm local_time{};
        localtime_s(&local_time, &stamp);
        wchar_t filename[64]{};
        if (wcsftime(filename, std::size(filename), L"Take-%Y%m%d-%H%M%S.wav", &local_time) == 0U) {
            filename[0] = L'\0';
        }
        recording_path_ = recordings / filename;
        const auto started = application_->start_audio_recording(recording_path_);
        if (!started) {
            (void)application_->set_track_input_monitor(recording_track_, false);
            throw std::runtime_error(started.error().message);
        }
    }

    void finish_recording(const std::string& track_id, std::uint64_t timeline_frame) {
        if (!application_->is_recording()) {
            throw std::runtime_error("Não existe uma gravação ativa.");
        }
        const std::string target = track_id.empty() ? recording_track_ : track_id;
        const std::string region_id =
            allocate_unique_region_id("recording-", recording_sequence_);
        const auto stopped = application_->stop_audio_recording_to_track(
            target, region_id, timeline_frame);
        (void)application_->set_track_input_monitor(target, false);
        require_success(stopped);

        const auto snapshot = application_->project_snapshot();
        require_success(snapshot);
        const auto selected_track = std::find_if(
            snapshot.value().tracks.begin(), snapshot.value().tracks.end(),
            [&target](const auto& track) { return track.id == target; });
        if (selected_track != snapshot.value().tracks.end()) {
            const auto inserted_region = std::find_if(
                selected_track->regions.begin(), selected_track->regions.end(),
                [&region_id](const auto& region) { return region.id == region_id; });
            if (inserted_region != selected_track->regions.end()) {
                playhead_frame_ = inserted_region->timeline_start_frame +
                    inserted_region->length_frames;
            }
        }
        start_engine();
        recording_path_.clear();
        recording_track_.clear();
    }

    void add_track(const std::string& name) {
        require_not_recording();
        const bool was_running = application_->audio_state() == vmsound::audio::AudioEngineState::Running;
        if (was_running) {
            playhead_frame_ = current_playhead_frame();
            require_success(application_->stop());
        }
        auto snapshot = application_->project_snapshot();
        require_success(snapshot);
        vmsound::projects::TrackDefinition track;
        track.id = "track-" + std::to_string(++track_sequence_);
        track.name = name.empty() ? "Faixa " + std::to_string(track_sequence_) : name;
        require_success(application_->add_track(std::move(track)));
        require_success(application_->save_project());
        if (was_running) start_engine();
    }

    void import_audio(
        const std::wstring& source,
        const std::string& requested_track_id,
        std::uint64_t timeline_start_frame) {
        require_not_recording();
        const bool was_running = application_->audio_state() == vmsound::audio::AudioEngineState::Running;
        if (was_running) {
            playhead_frame_ = current_playhead_frame();
            require_success(application_->stop());
        }
        auto imported = application_->import_audio_asset(source);
        require_success(imported);

        auto snapshot = application_->project_snapshot();
        require_success(snapshot);
        if (snapshot.value().tracks.empty()) {
            vmsound::projects::TrackDefinition track;
            track.id = "track-" + std::to_string(++track_sequence_);
            track.name = std::filesystem::path(source).stem().string();
            require_success(application_->add_track(std::move(track)));
            snapshot = application_->project_snapshot();
            require_success(snapshot);
        }

        const auto target = requested_track_id.empty()
            ? snapshot.value().tracks.begin()
            : std::find_if(
                snapshot.value().tracks.begin(), snapshot.value().tracks.end(),
                [&requested_track_id](const auto& track) {
                    return track.id == requested_track_id;
                });
        if (target == snapshot.value().tracks.end()) {
            throw std::runtime_error("A faixa selecionada não existe mais no projeto.");
        }
        vmsound::projects::ClipRegionDefinition region;
        region.id = allocate_unique_region_id("region-import-", region_sequence_);
        region.asset_id = imported.value().id;
        region.timeline_start_frame = timeline_start_frame;
        region.source_start_frame = 0U;
        const double project_rate = static_cast<double>(snapshot.value().settings.sample_rate);
        region.length_frames = std::max<std::uint64_t>(
            1U, static_cast<std::uint64_t>(
                std::floor(imported.value().duration_seconds * project_rate + 1.0e-9)));
        require_success(application_->add_timeline_region(target->id, std::move(region)));
        require_success(application_->save_project());
        if (was_running) start_engine();
    }

    void new_project(const std::wstring& path) {
        require_not_recording();
        const bool was_running = application_->audio_state() == vmsound::audio::AudioEngineState::Running;
        if (was_running) require_success(application_->stop());
        auto document = make_empty_project();
        document.name = wide_to_utf8(std::filesystem::path(path).stem().native());
        const auto saved = vmsound::projects::ProjectStore::save(path, document);
        require_success(saved);
        const auto replaced = application_->replace_project(path);
        if (!replaced) {
            if (was_running) (void)application_->start();
            throw std::runtime_error(replaced.error().message);
        }
        project_path_ = path;
        if (was_running) start_engine();
    }

    void open_project(const std::wstring& path) {
        require_not_recording();
        const bool was_running = application_->audio_state() == vmsound::audio::AudioEngineState::Running;
        if (was_running) require_success(application_->stop());
        const auto replaced = application_->replace_project(path);
        if (!replaced) {
            if (was_running) (void)application_->start();
            throw std::runtime_error(replaced.error().message);
        }
        project_path_ = path;
        if (was_running) start_engine();
    }

    void sync_project(const Json& args) {
        const auto found = args.find("project");
        if (found == args.end() || !found->is_object()) {
            throw std::runtime_error("A ponte recebeu um snapshot de projeto inválido.");
        }
        const auto desired_result = vmsound::projects::ProjectCodec::decode(found->dump());
        require_success(desired_result);
        auto desired = std::move(desired_result).value();
        auto current_result = application_->project_snapshot();
        require_success(current_result);
        const auto& initial = current_result.value();
        if (desired.settings.sample_rate != initial.settings.sample_rate) {
            throw std::runtime_error("A taxa de amostragem do projeto não pode ser alterada nesta beta.");
        }
        if (desired.assets.size() != initial.assets.size()) {
            throw std::runtime_error("Use Importar Áudio para adicionar ou remover mídias no motor nativo.");
        }

        // The AudioApplication rebuilds project topology and clip processing
        // only while the callback is quiescent. Detect every edit that reaches
        // those control-thread-only APIs; fader, pan, mute, solo, EQ and
        // compressor changes remain live and do not require a transport stop.
        bool structural_change = desired.tracks.size() != initial.tracks.size();
        if (!structural_change) {
            for (const auto& track : initial.tracks) {
                const auto next = std::find_if(
                    desired.tracks.begin(), desired.tracks.end(),
                    [&track](const auto& candidate) { return candidate.id == track.id; });
                if (next == desired.tracks.end() ||
                    next->name != track.name ||
                    next->regions.size() != track.regions.size()) {
                    structural_change = true;
                    break;
                }
                for (const auto& region : track.regions) {
                    const auto candidate = std::find_if(
                        next->regions.begin(), next->regions.end(),
                        [&region](const auto& item) { return item.id == region.id; });
                    if (candidate == next->regions.end() ||
                        candidate->timeline_start_frame != region.timeline_start_frame ||
                        candidate->source_start_frame != region.source_start_frame ||
                        candidate->length_frames != region.length_frames ||
                        candidate->gain_db != region.gain_db ||
                        candidate->fade_in_frames != region.fade_in_frames ||
                        candidate->fade_out_frames != region.fade_out_frames) {
                        structural_change = true;
                        break;
                    }
                }
                if (structural_change) break;
            }
        }

        if (structural_change) require_not_recording();
        const bool was_running = application_->audio_state() == vmsound::audio::AudioEngineState::Running;
        if (structural_change && was_running) {
            playhead_frame_ = current_playhead_frame();
            require_success(application_->stop());
        }

        const auto refreshed = application_->project_snapshot();
        require_success(refreshed);
        const auto& before = refreshed.value();

        for (const auto& old_track : before.tracks) {
            if (std::none_of(desired.tracks.begin(), desired.tracks.end(),
                [&old_track](const auto& item) { return item.id == old_track.id; })) {
                require_success(application_->remove_track(old_track.id));
            }
        }

        for (const auto& wanted : desired.tracks) {
            auto now = application_->project_snapshot();
            require_success(now);
            const auto found_track = std::find_if(
                now.value().tracks.begin(), now.value().tracks.end(),
                [&wanted](const auto& item) { return item.id == wanted.id; });
            if (found_track == now.value().tracks.end()) {
                vmsound::projects::TrackDefinition track = wanted;
                track.regions.clear();
                require_success(application_->add_track(std::move(track)));
            } else if (found_track->name != wanted.name) {
                require_success(application_->rename_track(wanted.id, wanted.name));
            }
        }

        auto current = application_->project_snapshot();
        require_success(current);
        for (const auto& track : desired.tracks) {
            const auto existing = std::find_if(
                current.value().tracks.begin(), current.value().tracks.end(),
                [&track](const auto& item) { return item.id == track.id; });
            if (existing == current.value().tracks.end()) continue;

            for (const auto& old_region : existing->regions) {
                if (std::none_of(track.regions.begin(), track.regions.end(),
                    [&old_region](const auto& region) { return region.id == old_region.id; })) {
                    require_success(application_->remove_timeline_region(track.id, old_region.id));
                }
            }
            auto after_removals = application_->project_snapshot();
            require_success(after_removals);
            const auto now_track = std::find_if(
                after_removals.value().tracks.begin(), after_removals.value().tracks.end(),
                [&track](const auto& item) { return item.id == track.id; });
            if (now_track == after_removals.value().tracks.end()) continue;

            for (const auto& wanted_region : track.regions) {
                const auto existing_region = std::find_if(
                    now_track->regions.begin(), now_track->regions.end(),
                    [&wanted_region](const auto& region) { return region.id == wanted_region.id; });
                if (existing_region == now_track->regions.end()) {
                    require_success(application_->add_timeline_region(track.id, wanted_region));
                } else if (
                    existing_region->timeline_start_frame != wanted_region.timeline_start_frame ||
                    existing_region->source_start_frame != wanted_region.source_start_frame ||
                    existing_region->length_frames != wanted_region.length_frames) {
                    require_success(application_->update_timeline_region(
                        track.id, wanted_region.id, wanted_region.timeline_start_frame,
                        wanted_region.source_start_frame, wanted_region.length_frames));
                }
                if (existing_region == now_track->regions.end() ||
                    existing_region->gain_db != wanted_region.gain_db ||
                    existing_region->fade_in_frames != wanted_region.fade_in_frames ||
                    existing_region->fade_out_frames != wanted_region.fade_out_frames) {
                    require_success(application_->set_timeline_region_processing(
                        track.id, wanted_region.id, wanted_region.gain_db,
                        wanted_region.fade_in_frames, wanted_region.fade_out_frames));
                }
            }
            current = application_->project_snapshot();
            require_success(current);
        }

        require_success(application_->set_project_tempo(desired.settings.tempo_bpm));

        for (const auto& track : desired.tracks) {
            require_success(application_->set_track_gain_db(track.id, track.gain_db));
            require_success(application_->set_track_pan(track.id, track.pan));
            require_success(application_->set_track_muted(track.id, track.muted));
            require_success(application_->set_track_solo(track.id, track.solo));
            for (std::size_t band = 0U; band < track.equalizer_bands.size(); ++band) {
                const auto& eq = track.equalizer_bands[band];
                require_success(application_->set_track_equalizer_band(
                    track.id, band, {
                        eq.enabled, eq.frequency_hz, eq.gain_db, eq.q
                    }));
            }
            const auto& compressor = track.compressor;
            require_success(application_->set_track_compressor_settings(track.id, {
                compressor.enabled, compressor.threshold_db, compressor.ratio,
                compressor.attack_ms, compressor.release_ms, compressor.knee_db,
                compressor.makeup_gain_db
            }));
        }
        require_success(application_->set_master_gain_db(desired.master_mix.gain_db));
        require_success(application_->set_master_pan(desired.master_mix.pan));
        require_success(application_->set_master_muted(desired.master_mix.muted));
        require_success(application_->save_project());
        if (structural_change && was_running) start_engine();
    }

    HINSTANCE instance_{nullptr};
    HWND window_{nullptr};
    ComPtr<ICoreWebView2Environment> environment_;
    ComPtr<ICoreWebView2Controller> controller_;
    ComPtr<ICoreWebView2> webview_;
    EventRegistrationToken message_token_{};
    std::unique_ptr<vmsound::app::AudioApplication> application_;
    std::filesystem::path project_path_;
    std::filesystem::path webview_user_data_path_;
    vmsound::audio::AudioDeviceConfig configured_audio_{};
    bool capture_available_{false};
    std::string recording_track_;
    std::filesystem::path recording_path_;
    std::uint64_t recording_start_frame_{0U};
    std::uint64_t track_sequence_{1U};
    std::uint64_t region_sequence_{0U};
    std::uint64_t recording_sequence_{0U};
    std::uint64_t playhead_frame_{0U};
};

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) {
        MessageBoxW(nullptr, L"Não foi possível inicializar o COM.", kWindowTitle,
            MB_OK | MB_ICONERROR);
        return 1;
    }

    VMStandaloneApp application(instance);
    if (!application.initialize()) {
        if (SUCCEEDED(apartment)) CoUninitialize();
        return 1;
    }
    const int result = application.run();
    if (SUCCEEDED(apartment)) CoUninitialize();
    return result;
}
#endif // _WIN32
