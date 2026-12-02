#pragma once

#include <string>
#include <utility>
#include <variant>

namespace vmsound::core {

enum class ErrorCode {
    InvalidArgument, InvalidState, Io, Parse, Validation,
    UnsupportedVersion, Backend, Internal
};

struct Error {
    ErrorCode code{ErrorCode::Internal};
    std::string message;
};

template <typename T>
class Result final {
public:
    [[nodiscard]] static Result success(T value) {
        return Result(std::move(value));
    }

    [[nodiscard]] static Result failure(ErrorCode code, std::string message) {
        return Result(Error{code, std::move(message)});
    }

    [[nodiscard]] bool has_value() const noexcept {
        return std::holds_alternative<T>(storage_);
    }

    [[nodiscard]] explicit operator bool() const noexcept { return has_value(); }
    [[nodiscard]] T& value() & { return std::get<T>(storage_); }
    [[nodiscard]] const T& value() const& { return std::get<T>(storage_); }
    [[nodiscard]] T&& value() && { return std::get<T>(std::move(storage_)); }
    [[nodiscard]] const Error& error() const { return std::get<Error>(storage_); }

private:
    explicit Result(T value) : storage_(std::move(value)) {}
    explicit Result(Error error) : storage_(std::move(error)) {}
    std::variant<T, Error> storage_;
};

template <>
class Result<void> final {
public:
    [[nodiscard]] static Result success() { return Result(true, {}); }

    [[nodiscard]] static Result failure(ErrorCode code, std::string message) {
        return Result(false, Error{code, std::move(message)});
    }

    [[nodiscard]] bool has_value() const noexcept { return succeeded_; }
    [[nodiscard]] explicit operator bool() const noexcept { return has_value(); }
    [[nodiscard]] const Error& error() const noexcept { return error_; }

private:
    Result(bool succeeded, Error error) : succeeded_(succeeded), error_(std::move(error)) {}
    bool succeeded_{false};
    Error error_{};
};

} // namespace vmsound::core
