#pragma once

#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace lyra::desktop {
enum class LLMErrorCode {
  Authentication,
  PermissionDenied,
  RateLimit,
  Network,
  Timeout,
  ContextLengthExceeded,
  InvalidRequest,
  UnsupportedCapability,
  ServerError,
  Unknown
};

struct LLMError {
  LLMErrorCode code = LLMErrorCode::Unknown;
  std::string message;
  std::optional<int> httpStatus;
  std::optional<std::string> providerCode;
};

// Use with QPromise::setException for non-streaming calls.
class LLMException : public std::runtime_error {
public:
  explicit LLMException(LLMError error)
      : std::runtime_error(error.message), details(std::move(error)) {}

  const LLMError &error() const noexcept { return details; }

private:
  LLMError details;
};
} // namespace lyra::desktop
