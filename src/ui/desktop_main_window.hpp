#pragma once

#include "app/audio_application.hpp"
#include "projects/project_document.hpp"

#include <QMainWindow>
#include <QTimer>

#include <array>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QProgressBar;
class QScrollArea;
class QSlider;
class QStackedWidget;
class QTableWidget;
class QToolButton;
class QWidget;
class QCloseEvent;

namespace vmsound::ui {

class TimelineCanvas;
class ProjectOverviewRibbon;
class TrackLevelMeter;

class DesktopMainWindow final : public QMainWindow {
public:
    DesktopMainWindow(
        std::unique_ptr<app::AudioApplication> application,
        std::filesystem::path project_path,
        bool capture_available,
        QWidget* parent = nullptr);
    ~DesktopMainWindow() override;

private:
    enum class Page : int {
        Project = 0,
        Editor,
        Mixer,
        Media,
        Effects,
        Export,
        Engine
    };

    void buildInterface();
    void buildHeader(QWidget* parent);
    void buildNavigation(QWidget* parent);
    void buildTransport(QWidget* parent);
    void buildPages();
    void buildInspector();
    [[nodiscard]] QWidget* buildProjectPage();
    [[nodiscard]] QWidget* buildEditorPage();
    [[nodiscard]] QWidget* buildMediaPage();
    [[nodiscard]] QWidget* buildEffectsPage();
    [[nodiscard]] QWidget* buildExportPage();
    [[nodiscard]] QWidget* buildEnginePage();

    void navigate(Page page);
    Page active_page_{Page::Project};
    void refreshViews();
    void refreshInspector();
    void refreshTransport();
    [[nodiscard]] projects::ProjectDocument projectSnapshot() const;
    [[nodiscard]] std::uint64_t projectDurationFrames(
        const projects::ProjectDocument& project) const;
    [[nodiscard]] std::uint64_t currentPlayheadFrame() const;
    void setPlayheadFrame(std::uint64_t frame);
    void showFailure(const QString& title, const std::string& message) const;
    void saveProject();
    void saveProjectAs();
    void openAudioAsSession();
    void newSession();
    void importAudio();
    [[nodiscard]] bool importAudioPath(const std::filesystem::path& source);
    [[nodiscard]] bool stopAudioForMutation(const QString& operation);
    void addTrack();
    void selectTrack(const std::string& track_id);
    void selectRegion(const std::string& track_id, const std::string& region_id);
    [[nodiscard]] bool withStoppedAudioEngine(const std::function<bool()>& edit);
    [[nodiscard]] bool commitRegionEdit(
        const std::string& track_id,
        const projects::ClipRegionDefinition& region);
    void startOrPausePlayback();
    void stopPlayback();
    void startPlayback();
    void startRecording();
    void stopRecording();
    void exportWav();
    void closeSafely();
    void closeEvent(QCloseEvent* event) override;

    void setTrackGain(const std::string& track_id, float value);
    void setTrackPan(const std::string& track_id, float value);
    void setTrackMute(const std::string& track_id, bool value);
    void setTrackSolo(const std::string& track_id, bool value);
    void setMasterGain(float value);
    void setMasterPan(float value);
    void setMasterMute(bool value);
    void updateTimeline();
    void requestMissingWaveforms();
    void collectWaveformResults();
    void refreshProjectOverviewRibbon();

    std::unique_ptr<app::AudioApplication> application_;
    std::filesystem::path project_path_;
    std::filesystem::path recording_path_;
    std::string selected_track_id_;
    std::string selected_region_id_;
    std::string recording_track_id_;
    std::uint64_t playhead_frame_{0U};
    std::uint64_t next_track_id_{2U};
    std::uint64_t next_region_id_{1U};
    std::uint64_t recording_sequence_{0U};
    std::uint64_t recording_start_frame_{0U};
    bool capture_available_{false};
    bool mixer_visible_{true};
    bool closing_{false};
    std::unordered_set<std::string> waveform_requests_;
    std::unordered_map<std::string, audio::WaveformPyramid> waveform_cache_;

    QWidget* root_{nullptr};
    QWidget* header_{nullptr};
    QWidget* navigation_{nullptr};
    QWidget* inspector_{nullptr};
    QWidget* transport_{nullptr};
    QStackedWidget* pages_{nullptr};
    QToolButton* inspector_toggle_{nullptr};
    QToolButton* nav_buttons_[7]{};
    QLabel* project_title_{nullptr};
    QLabel* transport_clock_{nullptr};
    QLabel* transport_total_{nullptr};
    QLabel* transport_state_{nullptr};
    QLabel* output_peak_{nullptr};
    QProgressBar* transport_progress_{nullptr};
    QProgressBar* master_left_{nullptr};
    QProgressBar* master_right_{nullptr};
    QPushButton* play_button_{nullptr};
    QPushButton* record_button_{nullptr};
    QPushButton* mixer_toggle_{nullptr};
    QWidget* mixer_panel_{nullptr};
    QWidget* editor_toolbar_{nullptr};
    QScrollArea* timeline_scroll_{nullptr};
    TimelineCanvas* timeline_{nullptr};
    ProjectOverviewRibbon* overview_ribbon_{nullptr};
    std::unordered_map<std::string, std::array<TrackLevelMeter*, 2>> track_meters_;
    QTimer refresh_timer_;
};

} // namespace vmsound::ui
