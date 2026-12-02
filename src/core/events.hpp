#pragma once

#include <string>
#include <variant>

namespace vmsound::core {

struct ProjectCreatedEvent { std::string project_id; };
struct ProjectOpenedEvent { std::string project_id; };
struct ProjectSavedEvent { std::string project_id; };

struct PlaybackStateChangedEvent {
    enum class State { Stopped, Playing, Paused };
    State state{State::Stopped};
};

struct ProcessingProgressEvent {
    std::string operation_id;
    float normalized_progress{0.0F};
};

struct ProcessingCompletedEvent { std::string operation_id; };

struct ApplicationErrorEvent {
    std::string subsystem;
    std::string message;
};

using AppEvent = std::variant<
    ProjectCreatedEvent, ProjectOpenedEvent, ProjectSavedEvent,
    PlaybackStateChangedEvent, ProcessingProgressEvent,
    ProcessingCompletedEvent, ApplicationErrorEvent
>;

} // namespace vmsound::core
