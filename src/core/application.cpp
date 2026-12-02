#include "core/application.hpp"

#include <utility>

namespace vmsound::core {

Result<void> Application::add_service(std::shared_ptr<IService> service) {
    if (state_ != ApplicationState::Stopped) {
        return Result<void>::failure(ErrorCode::InvalidState,
            "Services can only be registered while the application is stopped.");
    }
    if (!service) {
        return Result<void>::failure(ErrorCode::InvalidArgument, "Service cannot be null.");
    }
    services_.push_back(std::move(service));
    return Result<void>::success();
}

Result<void> Application::start() {
    if (state_ != ApplicationState::Stopped) {
        return Result<void>::failure(ErrorCode::InvalidState,
            "Application can only start from the stopped state.");
    }

    state_ = ApplicationState::Starting;
    started_services_ = 0;

    for (const auto& service : services_) {
        const auto result = service->start();
        if (!result) {
            while (started_services_ > 0) {
                --started_services_;
                (void)services_[started_services_]->stop();
            }
            state_ = ApplicationState::Stopped;
            return Result<void>::failure(result.error().code, result.error().message);
        }
        ++started_services_;
    }

    state_ = ApplicationState::Running;
    return Result<void>::success();
}

Result<void> Application::stop() {
    if (state_ == ApplicationState::Stopped) {
        return Result<void>::success();
    }
    if (state_ != ApplicationState::Running) {
        return Result<void>::failure(ErrorCode::InvalidState,
            "Application can only stop from the running state.");
    }

    state_ = ApplicationState::Stopping;
    bool failed = false;
    Error first_error{};

    while (started_services_ > 0) {
        --started_services_;
        const auto result = services_[started_services_]->stop();
        if (!result && !failed) {
            failed = true;
            first_error = result.error();
        }
    }

    state_ = ApplicationState::Stopped;
    if (failed) {
        return Result<void>::failure(first_error.code, first_error.message);
    }
    return Result<void>::success();
}

} // namespace vmsound::core
