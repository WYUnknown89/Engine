#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace arpg::logging {
class Logger;
}

namespace arpg::platform {
class IDesktopPlatform;
}

namespace arpg::renderer {

struct Matrix4 {
    std::array<float, 16U> elements{};
};

[[nodiscard]] constexpr auto identity_matrix4() noexcept -> Matrix4 {
    return {
        .elements = {1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F}};
}

struct CameraMatrices {
    Matrix4 view{identity_matrix4()};
    Matrix4 projection{identity_matrix4()};
};

[[nodiscard]] auto make_m4_smoke_camera(float aspect_ratio) noexcept -> CameraMatrices;

struct ShaderPaths {
    std::filesystem::path vertex{};
    std::filesystem::path fragment{};
};

struct FrameInput {
    CameraMatrices camera{};
};

enum class FrameDisposition : std::uint8_t {
    presented,
    suspended,
    recreated_without_presentation,
    fatal_error,
};

enum class RendererError : std::uint8_t {
    none,
    invalid_configuration,
    vulkan_unavailable,
    incompatible_vulkan,
    no_suitable_device,
    surface_failure,
    swapchain_failure,
    shader_failure,
    resource_failure,
    device_lost,
    internal_failure,
};

struct FrameResult {
    FrameDisposition disposition{FrameDisposition::fatal_error};
    RendererError error{RendererError::none};
    bool swapchain_recreated{false};
};

struct RendererStatistics {
    std::uint64_t submitted_frames{0U};
    std::uint64_t presented_frames{0U};
    std::uint64_t swapchain_recreations{0U};
    std::uint64_t validation_warnings{0U};
    std::uint64_t validation_errors{0U};
    std::uint64_t renderer_cpu_allocations{0U};
    std::uint64_t gpu_allocations{0U};
    bool validation_enabled{false};
};

struct RendererInfo {
    std::array<char, 256U> device_name{};
    std::uint32_t api_version{0U};
    std::uint32_t driver_version{0U};
    std::uint32_t surface_format{0U};
    std::uint32_t present_mode{0U};
    std::uint32_t swapchain_image_count{0U};
    std::uint32_t frame_slot_count{2U};
};

struct RendererCreateInfo {
    platform::IDesktopPlatform& platform;
    logging::Logger& logger;
    ShaderPaths shaders{};
};

struct RendererCreateResult;

[[nodiscard]] auto create_renderer(RendererCreateInfo create_info) -> RendererCreateResult;

class Renderer final {
  public:
    class Impl;

    ~Renderer();

    Renderer(const Renderer&) = delete;
    auto operator=(const Renderer&) -> Renderer& = delete;
    Renderer(Renderer&&) = delete;
    auto operator=(Renderer&&) -> Renderer& = delete;

    [[nodiscard]] auto render(const FrameInput& input) noexcept -> FrameResult;
    [[nodiscard]] auto statistics() const noexcept -> RendererStatistics;
    [[nodiscard]] auto info() const noexcept -> RendererInfo;
    [[nodiscard]] auto last_error() const noexcept -> std::string_view;
    void shutdown() noexcept;

  private:
    explicit Renderer(std::unique_ptr<Impl> implementation) noexcept;
    std::unique_ptr<Impl> implementation_;

    friend struct RendererCreateResult;
    friend auto create_renderer(RendererCreateInfo create_info) -> RendererCreateResult;
};

struct RendererCreateResult {
    std::unique_ptr<Renderer> renderer{};
    RendererError error{RendererError::none};
    std::string message{};

    [[nodiscard]] auto succeeded() const noexcept -> bool { return renderer != nullptr; }
};

} // namespace arpg::renderer
