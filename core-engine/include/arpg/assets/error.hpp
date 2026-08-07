#pragma once

#include <optional>
#include <string>
#include <utility>

namespace arpg::assets {

enum class AssetErrorCode {
    none,
    invalid_argument,
    invalid_path,
    not_found,
    io_failure,
    invalid_metadata,
    duplicate_id,
    duplicate_path,
    case_collision,
    unsupported_type,
    unsupported_format,
    incompatible_version,
    representational_limit_exceeded,
    safety_limit_exceeded,
    allocation_failure,
    importer_failure,
    shader_compiler_failure,
    shader_validator_failure,
    corrupt_catalog,
    corrupt_artifact,
    stale_artifact,
    missing_dependency,
    self_dependency,
    cyclic_dependency,
    type_mismatch,
    invalid_handle,
    stale_handle,
    entropy_failure,
    internal_failure,
};

struct AssetError {
    AssetErrorCode code{AssetErrorCode::none};
    std::string message{};
};

template <typename T> class AssetResult {
  public:
    [[nodiscard]] static auto success(T value) -> AssetResult {
        AssetResult result;
        result.value_.emplace(std::move(value));
        return result;
    }

    [[nodiscard]] static auto failure(AssetErrorCode code, std::string message) -> AssetResult {
        AssetResult result;
        result.error_ = AssetError{.code = code, .message = std::move(message)};
        return result;
    }

    [[nodiscard]] auto succeeded() const noexcept -> bool { return value_.has_value(); }
    [[nodiscard]] explicit operator bool() const noexcept { return succeeded(); }
    [[nodiscard]] auto value() & -> T& { return *value_; }
    [[nodiscard]] auto value() const& -> const T& { return *value_; }
    [[nodiscard]] auto value() && -> T&& { return std::move(*value_); }
    [[nodiscard]] auto error() const noexcept -> const AssetError& { return *error_; }

  private:
    std::optional<T> value_{};
    std::optional<AssetError> error_{};
};

template <> class AssetResult<void> {
  public:
    [[nodiscard]] static auto success() -> AssetResult {
        AssetResult result;
        result.succeeded_ = true;
        return result;
    }

    [[nodiscard]] static auto failure(AssetErrorCode code, std::string message) -> AssetResult {
        AssetResult result;
        result.error_ = AssetError{.code = code, .message = std::move(message)};
        return result;
    }

    [[nodiscard]] auto succeeded() const noexcept -> bool { return succeeded_; }
    [[nodiscard]] explicit operator bool() const noexcept { return succeeded(); }
    [[nodiscard]] auto error() const noexcept -> const AssetError& { return *error_; }

  private:
    bool succeeded_{false};
    std::optional<AssetError> error_{};
};

} // namespace arpg::assets
