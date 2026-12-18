#include "ui/desktop_main_window.hpp"

#include "app/audio_application.hpp"
#include "platform/windows/wasapi_render_backend.hpp"
#include "projects/project_media_asset_loader.hpp"
#include "projects/project_store.hpp"

#include <QApplication>
#include <QIcon>
#include <QMessageBox>
#include <QCoreApplication>

#include <Windows.h>
#include <ShlObj.h>

#include <algorithm>
#include <cstdint>
#include <chrono>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

[[nodiscard]] std::filesystem::path localAppDataPath() {
    PWSTR raw = nullptr;
    const HRESULT result = SHGetKnownFolderPath(
        FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &raw);
    if (FAILED(result) || raw == nullptr) {
        if (raw != nullptr) CoTaskMemFree(raw);
        throw std::runtime_error("Não foi possível localizar a pasta LocalAppData do Windows.");
    }
    std::filesystem::path path(raw);
    CoTaskMemFree(raw);
    return path;
}

[[nodiscard]] vmsound::projects::ProjectDocument makeEmptyProject() {
    vmsound::projects::ProjectDocument project;
    project.id = "vmsound-" + std::to_string(
        static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    project.name = "VM SOUND 0.1.5";
    project.settings.sample_rate = 48000U;
    project.settings.tempo_bpm = 120.0;

    vmsound::projects::TrackDefinition track;
    track.id = "track-1";
    track.name = "Faixa 1";
    project.tracks.push_back(std::move(track));
    return project;
}

} // namespace

int main(int argc, char* argv[]) {
    const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com_result) && com_result != RPC_E_CHANGED_MODE) {
        MessageBoxW(nullptr, L"Não foi possível inicializar o COM do Windows.",
            L"VM SOUND", MB_OK | MB_ICONERROR);
        return 1;
    }

    int exit_code = 1;
    try {
        QApplication application(argc, argv);
        QCoreApplication::setOrganizationName(QStringLiteral("TZX OmniCore"));
        QCoreApplication::setOrganizationDomain(QStringLiteral("tzxomnicore.local"));
        QCoreApplication::setApplicationName(QStringLiteral("VM SOUND"));
        QCoreApplication::setApplicationVersion(QStringLiteral("0.1.5"));
        QApplication::setWindowIcon(QIcon(QCoreApplication::applicationDirPath() + QStringLiteral("/vmsound.ico")));

        const auto project_path = localAppDataPath() /
            L"VM SOUND" / L"Projects" / L"VM SOUND 0.1.5.workspace";
        std::error_code directory_error;
        std::filesystem::create_directories(project_path.parent_path(), directory_error);
        if (directory_error) {
            throw std::runtime_error(
                "Não foi possível criar a pasta de projetos: " + directory_error.message());
        }

        if (!std::filesystem::exists(project_path)) {
            const auto saved = vmsound::projects::ProjectStore::save(
                project_path, makeEmptyProject());
            if (!saved) throw std::runtime_error(saved.error().message);
        }

        const auto capture_devices =
            vmsound::audio::WasapiRenderBackend::enumerate_capture_devices();
        std::wstring capture_endpoint;
        const bool capture_available =
            capture_devices && !capture_devices.value().empty();
        if (capture_available) {
            const auto& devices = capture_devices.value();
            const auto selected = std::find_if(
                devices.begin(), devices.end(),
                [](const auto& device) { return device.is_default; });
            capture_endpoint = selected != devices.end()
                ? selected->id
                : devices.front().id;
        }

        const vmsound::audio::AudioDeviceConfig audio_config{
            48000.0, 512U, capture_available ? 1U : 0U, 2U
        };
        auto created = vmsound::app::AudioApplication::create_default_for_project(
            project_path,
            audio_config,
            {},
            {},
            vmsound::projects::ProjectMediaAssetLoader::default_max_total_decoded_bytes,
            std::move(capture_endpoint));
        if (!created) throw std::runtime_error(created.error().message);

        vmsound::ui::DesktopMainWindow window(
            std::move(created).value(), project_path, capture_available);
        window.show();
        exit_code = application.exec();
    } catch (const std::exception& exception) {
        const auto message = QString::fromUtf8(exception.what());
        QMessageBox::critical(
            nullptr, QStringLiteral("VM SOUND — Erro de inicialização"), message);
    } catch (...) {
        QMessageBox::critical(
            nullptr, QStringLiteral("VM SOUND — Erro de inicialização"),
            QStringLiteral("O aplicativo encontrou um erro desconhecido ao iniciar."));
    }

    if (SUCCEEDED(com_result)) CoUninitialize();
    return exit_code;
}
