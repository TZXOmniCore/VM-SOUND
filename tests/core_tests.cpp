#include "core/application.hpp"
#include "core/event_bus.hpp"
#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
class RecordingService final : public vmsound::core::IService {
public:
    RecordingService(std::string name, std::vector<std::string>& log, bool fail = false)
        : name_(std::move(name)), log_(log), fail_(fail) {}
    [[nodiscard]] vmsound::core::Result<void> start() override {
        log_.push_back("start:" + name_);
        if (fail_) return vmsound::core::Result<void>::failure(
            vmsound::core::ErrorCode::Backend, "synthetic start failure");
        return vmsound::core::Result<void>::success();
    }
    [[nodiscard]] vmsound::core::Result<void> stop() override {
        log_.push_back("stop:" + name_);
        return vmsound::core::Result<void>::success();
    }
private:
    std::string name_;
    std::vector<std::string>& log_;
    bool fail_;
};
} // namespace

TEST_CASE("Application starts services in order and stops in reverse order") {
    using namespace vmsound::core;
    std::vector<std::string> log;
    Application app;
    REQUIRE(app.add_service(std::make_shared<RecordingService>("audio", log)));
    REQUIRE(app.add_service(std::make_shared<RecordingService>("projects", log)));
    REQUIRE(app.start());
    REQUIRE(app.state() == ApplicationState::Running);
    REQUIRE_FALSE(app.add_service(std::make_shared<RecordingService>("late", log)));
    REQUIRE(app.stop());
    REQUIRE(app.state() == ApplicationState::Stopped);
    REQUIRE(log == std::vector<std::string>{
        "start:audio", "start:projects", "stop:projects", "stop:audio"
    });
}

TEST_CASE("Application rolls back started services when startup fails") {
    using namespace vmsound::core;
    std::vector<std::string> log;
    Application app;
    REQUIRE(app.add_service(std::make_shared<RecordingService>("first", log)));
    REQUIRE(app.add_service(std::make_shared<RecordingService>("broken", log, true)));
    REQUIRE_FALSE(app.start());
    REQUIRE(app.state() == ApplicationState::Stopped);
    REQUIRE(log == std::vector<std::string>{"start:first", "start:broken", "stop:first"});
}

TEST_CASE("EventBus publishes typed events and supports unsubscription") {
    using namespace vmsound::core;
    EventBus bus;
    int received = 0;
    const auto id = bus.subscribe([&received](const AppEvent& event) {
        if (std::holds_alternative<ProjectOpenedEvent>(event)) ++received;
    });
    REQUIRE(id != 0);
    REQUIRE(bus.publish(ProjectOpenedEvent{"project-1"}));
    REQUIRE(received == 1);
    bus.unsubscribe(id);
    REQUIRE(bus.publish(ProjectOpenedEvent{"project-2"}));
    REQUIRE(received == 1);
    REQUIRE(bus.subscribe({}) == 0);
}

TEST_CASE("EventBus isolates throwing handlers and reports delivery failure") {
    using namespace vmsound::core;
    EventBus bus;
    int later_handler_called = 0;
    (void)bus.subscribe([](const AppEvent&) { throw std::runtime_error("handler fault"); });
    (void)bus.subscribe([&later_handler_called](const AppEvent&) { ++later_handler_called; });
    const auto result = bus.publish(ProjectOpenedEvent{"project-3"});
    REQUIRE_FALSE(result);
    REQUIRE(result.error().code == ErrorCode::Internal);
    REQUIRE(later_handler_called == 1);
}
