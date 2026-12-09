#pragma once

#include "audio/waveform_analysis.hpp"
#include "core/result.hpp"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace vmsound::audio {

using WaveformAnalysisJobId = std::uint64_t;

enum class WaveformAnalysisJobState {
    Completed,
    Failed,
    Cancelled
};

struct WaveformAnalysisCompletion final {
    WaveformAnalysisJobId id{0U};
    // Stable identity of the submitted source; empty only for the clip-only
    // submit overload that deliberately has no project asset identity.
    std::string asset_id;
    std::uint64_t project_generation{0U};
    WaveformAnalysisJobState state{WaveformAnalysisJobState::Failed};
    std::optional<WaveformPyramid> waveform;
    std::optional<core::Error> error;
    std::optional<core::Error> cache_warning;
    bool cache_hit{false};
};

// A bounded single-worker service for waveform analysis. The worker owns no
// device or engine resources and never runs from the audio callback. Results
// are delivered through polling or a control-thread timed wait, not callbacks.
class WaveformAnalysisService final {
public:
    explicit WaveformAnalysisService(std::size_t max_outstanding_jobs = 2U);
    WaveformAnalysisService(
        std::filesystem::path project_root,
        std::size_t max_outstanding_jobs = 2U,
        std::uint64_t project_generation = 0U);
    ~WaveformAnalysisService();

    WaveformAnalysisService(const WaveformAnalysisService&) = delete;
    WaveformAnalysisService& operator=(const WaveformAnalysisService&) = delete;
    WaveformAnalysisService(WaveformAnalysisService&&) = delete;
    WaveformAnalysisService& operator=(WaveformAnalysisService&&) = delete;

    [[nodiscard]] core::Result<WaveformAnalysisJobId> submit(
        std::shared_ptr<const DecodedAudioClip> clip,
        WaveformBuildOptions options = {});
    [[nodiscard]] core::Result<WaveformAnalysisJobId> submit(
        std::string asset_id,
        std::shared_ptr<const DecodedAudioClip> clip,
        WaveformBuildOptions options = {});

    // Returns false when the job is unknown or its completion is already ready.
    [[nodiscard]] bool cancel(WaveformAnalysisJobId id);
    void cancel_all();

    [[nodiscard]] std::optional<WaveformAnalysisCompletion> try_take_completed();
    [[nodiscard]] std::optional<WaveformAnalysisCompletion> wait_take_completed(
        std::chrono::milliseconds timeout);

    [[nodiscard]] std::size_t outstanding_job_count() const;

private:
    struct Job;
    void worker_loop() noexcept;

    const std::size_t max_outstanding_jobs_;
    std::filesystem::path project_root_;
    const std::uint64_t project_generation_;
    mutable std::mutex mutex_;
    std::condition_variable condition_;
    std::vector<std::shared_ptr<Job>> pending_;
    std::shared_ptr<Job> active_;
    std::vector<WaveformAnalysisCompletion> completed_;
    std::thread worker_;
    std::size_t outstanding_jobs_{0U};
    bool stopping_{false};
};

} // namespace vmsound::audio
