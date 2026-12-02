#pragma once

#include "core/result.hpp"

#include <cstddef>
#include <memory>
#include <vector>

namespace vmsound::core {

class IService {
public:
    virtual ~IService() = default;
    [[nodiscard]] virtual Result<void> start() = 0;
    [[nodiscard]] virtual Result<void> stop() = 0;
};

enum class ApplicationState { Stopped, Starting, Running, Stopping };

// Registration/start/stop are serialized by the application control thread.
// Services start in registration order and stop in reverse order.
class Application final {
public:
    [[nodiscard]] Result<void> add_service(std::shared_ptr<IService> service);
    [[nodiscard]] Result<void> start();
    [[nodiscard]] Result<void> stop();

    [[nodiscard]] ApplicationState state() const noexcept { return state_; }
    [[nodiscard]] std::size_t service_count() const noexcept { return services_.size(); }

private:
    std::vector<std::shared_ptr<IService>> services_;
    std::size_t started_services_{0};
    ApplicationState state_{ApplicationState::Stopped};
};

} // namespace vmsound::core
