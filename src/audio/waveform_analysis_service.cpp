#include "audio/waveform_analysis_service.hpp"
#include "audio/waveform_cache.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <new>
#include <string>
#include <stdexcept>
#include <stop_token>
#include <utility>

namespace vmsound::audio {
namespace {

std::atomic<WaveformAnalysisJobId> g_next_waveform_job_id{1U};

[[nodiscard]] WaveformAnalysisJobId allocate_waveform_job_id() noexcept {
    auto id = g_next_waveform_job_id.fetch_add(1U, std::memory_order_relaxed);
    if (id == 0U) {
        id = g_next_waveform_job_id.fetch_add(1U, std::memory_order_relaxed);
    }
    return id;
}

} // namespace

struct WaveformAnalysisService::Job final {
    WaveformAnalysisJobId id{0U};
    std::string asset_id;
    std::shared_ptr<const DecodedAudioClip> clip;
    WaveformBuildOptions options;
    std::stop_source cancellation;
};

WaveformAnalysisService::WaveformAnalysisService(
    std::size_t max_outstanding_jobs)
    : WaveformAnalysisService(std::filesystem::path{}, max_outstanding_jobs, 0U) {}

WaveformAnalysisService::WaveformAnalysisService(
    std::filesystem::path project_root,
    std::size_t max_outstanding_jobs,
    std::uint64_t project_generation)
    : max_outstanding_jobs_(max_outstanding_jobs),
      project_root_(std::move(project_root)),
      project_generation_(project_generation) {
    if (max_outstanding_jobs_ == 0U || max_outstanding_jobs_ > 64U) {
        throw std::invalid_argument(
            "Waveform analysis service capacity must be between 1 and 64 jobs.");
    }

    // Reserve all queue storage before starting the worker. A completed job
    // consumes one outstanding slot until its result is taken, so completions
    // cannot grow beyond this reserved capacity.
    pending_.reserve(max_outstanding_jobs_);
    completed_.reserve(max_outstanding_jobs_);
    worker_ = std::thread(&WaveformAnalysisService::worker_loop, this);
}

WaveformAnalysisService::~WaveformAnalysisService() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        if (active_) active_->cancellation.request_stop();
        for (const auto& job : pending_) {
            if (job) job->cancellation.request_stop();
        }
    }
    condition_.notify_all();
    if (worker_.joinable()) worker_.join();
}

core::Result<WaveformAnalysisJobId> WaveformAnalysisService::submit(
    std::shared_ptr<const DecodedAudioClip> clip,
    WaveformBuildOptions options) {
    return submit({}, std::move(clip), options);
}

core::Result<WaveformAnalysisJobId> WaveformAnalysisService::submit(
    std::string asset_id,
    std::shared_ptr<const DecodedAudioClip> clip,
    WaveformBuildOptions options) {
    if (!clip || !clip->is_valid() || clip->frame_count == 0U) {
        return core::Result<WaveformAnalysisJobId>::failure(
            core::ErrorCode::InvalidArgument,
            "Waveform analysis requires a valid, non-empty decoded clip.");
    }

    try {
        auto job = std::make_shared<Job>();
        job->asset_id = std::move(asset_id);
        job->clip = std::move(clip);
        job->options = options;

        WaveformAnalysisJobId submitted_id = 0U;
        {
            std::lock_guard lock(mutex_);
            if (stopping_) {
                return core::Result<WaveformAnalysisJobId>::failure(
                    core::ErrorCode::InvalidState,
                    "Waveform analysis service is shutting down.");
            }
            if (outstanding_jobs_ >= max_outstanding_jobs_) {
                return core::Result<WaveformAnalysisJobId>::failure(
                    core::ErrorCode::InvalidState,
                    "Waveform analysis queue is full; consume a result before submitting more work.");
            }

            const auto id = allocate_waveform_job_id();
            job->id = id;
            submitted_id = id;
            pending_.push_back(std::move(job));
            ++outstanding_jobs_;
        }

        condition_.notify_one();
        return core::Result<WaveformAnalysisJobId>::success(submitted_id);
    } catch (const std::bad_alloc&) {
        return core::Result<WaveformAnalysisJobId>::failure(
            core::ErrorCode::Internal,
            "Insufficient memory to submit waveform analysis.");
    }
}

bool WaveformAnalysisService::cancel(WaveformAnalysisJobId id) {
    if (id == 0U) return false;
    std::lock_guard lock(mutex_);
    if (active_ && active_->id == id) {
        active_->cancellation.request_stop();
        return true;
    }
    const auto found = std::find_if(
        pending_.begin(), pending_.end(),
        [id](const std::shared_ptr<Job>& job) {
            return job && job->id == id;
        });
    if (found == pending_.end()) return false;
    (*found)->cancellation.request_stop();
    return true;
}

void WaveformAnalysisService::cancel_all() {
    std::lock_guard lock(mutex_);
    if (active_) active_->cancellation.request_stop();
    for (const auto& job : pending_) {
        if (job) job->cancellation.request_stop();
    }
}

std::optional<WaveformAnalysisCompletion>
WaveformAnalysisService::try_take_completed() {
    std::lock_guard lock(mutex_);
    if (completed_.empty()) return std::nullopt;
    auto completion = std::move(completed_.front());
    completed_.erase(completed_.begin());
    --outstanding_jobs_;
    return completion;
}

std::optional<WaveformAnalysisCompletion>
WaveformAnalysisService::wait_take_completed(
    std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    condition_.wait_for(lock, timeout, [this] {
        return stopping_ || !completed_.empty();
    });
    if (completed_.empty()) return std::nullopt;
    auto completion = std::move(completed_.front());
    completed_.erase(completed_.begin());
    --outstanding_jobs_;
    return completion;
}

std::size_t WaveformAnalysisService::outstanding_job_count() const {
    std::lock_guard lock(mutex_);
    return outstanding_jobs_;
}

void WaveformAnalysisService::worker_loop() noexcept {
    for (;;) {
        std::shared_ptr<Job> job;
        {
            std::unique_lock lock(mutex_);
            condition_.wait(lock, [this] {
                return stopping_ || !pending_.empty();
            });
            if (stopping_) return;

            job = std::move(pending_.front());
            pending_.erase(pending_.begin());
            active_ = job;
        }

        WaveformAnalysisCompletion completion;
        completion.id = job->id;
        completion.project_generation = project_generation_;
        // Transfer the already-owned identifier without allocating inside this
        // noexcept worker loop; cache operations use the completion's copy.
        completion.asset_id = std::move(job->asset_id);
        if (job->cancellation.stop_requested()) {
            completion.state = WaveformAnalysisJobState::Cancelled;
        } else {
            try {
                const bool cache_enabled =
                    !project_root_.empty() && !completion.asset_id.empty();

                if (cache_enabled) {
                    auto cached = WaveformCacheStore::load(
                        project_root_, completion.asset_id, *job->clip, job->options,
                        WaveformCacheLimits{}, job->cancellation.get_token());
                    if (!cached) {
                        completion.cache_warning.emplace(cached.error());
                    } else if (cached.value().has_value()) {
                        completion.state = WaveformAnalysisJobState::Completed;
                        completion.cache_hit = true;
                        completion.waveform.emplace(
                            std::move(*cached.value()));
                    }
                }

                if (!completion.waveform.has_value() &&
                    !job->cancellation.stop_requested()) {
                    auto result = build_waveform_pyramid(
                        *job->clip, job->options, job->cancellation.get_token());
                    if (job->cancellation.stop_requested()) {
                        completion.state = WaveformAnalysisJobState::Cancelled;
                    } else if (result) {
                        completion.state = WaveformAnalysisJobState::Completed;
                        completion.waveform.emplace(std::move(result).value());
                        if (cache_enabled) {
                            const auto saved = WaveformCacheStore::store(
                                project_root_, completion.asset_id, *job->clip,
                                *completion.waveform, job->options,
                                WaveformCacheLimits{}, job->cancellation.get_token());
                            if (!saved && !completion.cache_warning.has_value()) {
                                completion.cache_warning.emplace(saved.error());
                            }
                        }
                    } else {
                        completion.state = WaveformAnalysisJobState::Failed;
                        completion.error.emplace(result.error());
                    }
                }
            } catch (const std::exception& exception) {
                completion.state = WaveformAnalysisJobState::Failed;
                completion.waveform.reset();
                completion.error.emplace(core::Error{
                    core::ErrorCode::Internal,
                    std::string("Waveform worker failed: ") + exception.what()});
            } catch (...) {
                completion.state = WaveformAnalysisJobState::Failed;
                completion.waveform.reset();
                completion.error.emplace(core::Error{
                    core::ErrorCode::Internal,
                    "Waveform worker failed with an unknown exception."});
            }
        }

        {
            std::lock_guard lock(mutex_);
            active_.reset();
            if (stopping_) return;
            // Close the race where cancel() arrives after the processor's
            // final token check but before the completion is published.
            if (job->cancellation.stop_requested()) {
                completion.state = WaveformAnalysisJobState::Cancelled;
                completion.waveform.reset();
                completion.error.reset();
                completion.cache_warning.reset();
                completion.cache_hit = false;
            }
            // Every accepted job occupies one outstanding slot until its
            // completion is consumed, so this vector never exceeds its reserve.
            completed_.push_back(std::move(completion));
        }
        condition_.notify_all();
    }
}

} // namespace vmsound::audio
