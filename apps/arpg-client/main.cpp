#include "arpg/assets/asset_manager.hpp"
#include "arpg/assets/store.hpp"
#include "arpg/assets/types.hpp"
#include "arpg/diagnostics/timing_metrics.hpp"
#include "arpg/logging/console_sink.hpp"
#include "arpg/logging/logger.hpp"
#include "arpg/platform/desktop_platform.hpp"
#include "arpg/renderer/renderer.hpp"
#include "arpg/runtime/runtime_loop.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <string_view>
#include <utility>

namespace {

enum class SmokeMode : std::uint8_t {
    none,
    ticks_with_renderer,
    presented_frames,
    resize_presented_frames,
    platform_only_ticks,
};

struct ClientOptions {
    SmokeMode smoke_mode{SmokeMode::none};
    std::uint64_t limit{0U};
};

class Client final : public arpg::runtime::IRuntimeClient {
  public:
    Client(const ClientOptions options, arpg::platform::IPlatform& platform, arpg::renderer::Renderer* const renderer,
           const arpg::renderer::GpuMeshHandle mesh, const arpg::renderer::GpuTextureHandle texture,
           arpg::logging::Logger& logger) noexcept
        : options_(options), platform_(platform), renderer_(renderer), mesh_(mesh), texture_(texture), logger_(logger) {
    }

    auto fixed_update(const arpg::runtime::FixedTickContext& context,
                      const arpg::input::InputSnapshot& input) noexcept -> arpg::runtime::CallbackControl override {
        for (const auto& transition : input.transitions) {
            if (transition.type == arpg::input::InputTransitionType::key_pressed &&
                transition.key == arpg::input::Key::escape) {
                return arpg::runtime::CallbackControl::request_stop;
            }
        }
        if ((options_.smoke_mode == SmokeMode::ticks_with_renderer ||
             options_.smoke_mode == SmokeMode::platform_only_ticks) &&
            context.tick_index + 1U >= options_.limit) {
            return arpg::runtime::CallbackControl::request_stop;
        }
        return arpg::runtime::CallbackControl::continue_running;
    }

    auto render(const arpg::runtime::RenderContext&) noexcept -> arpg::runtime::CallbackControl override {
        if (renderer_ == nullptr) {
            return arpg::runtime::CallbackControl::continue_running;
        }
        const auto extent = platform_.state().framebuffer_extent;
        const auto aspect = static_cast<float>(extent.width) / static_cast<float>(extent.height);
        const auto result = renderer_->render(
            {.camera = arpg::renderer::make_m4_smoke_camera(aspect), .mesh = mesh_, .texture = texture_});
        if (result.disposition == arpg::renderer::FrameDisposition::fatal_error) {
            static_cast<void>(logger_.write(arpg::logging::LogSeverity::error, "renderer", renderer_->last_error()));
            return arpg::runtime::CallbackControl::failure;
        }
        if (result.disposition == arpg::renderer::FrameDisposition::presented) {
            ++presented_frames_;
            if ((options_.smoke_mode == SmokeMode::presented_frames ||
                 options_.smoke_mode == SmokeMode::resize_presented_frames) &&
                presented_frames_ >= options_.limit) {
                return arpg::runtime::CallbackControl::request_stop;
            }
        }
        return arpg::runtime::CallbackControl::continue_running;
    }

    void on_overload(const arpg::runtime::OverloadEvent& event) noexcept override {
        std::array<char, 128U> message{};
        const auto length = std::snprintf(message.data(), message.size(), "discarded=%llu clamped=%s",
                                          static_cast<unsigned long long>(event.discarded_tick_count),
                                          event.frame_delta_clamped ? "true" : "false");
        const auto message_length =
            length > 0 ? (static_cast<std::size_t>(length) < message.size() ? static_cast<std::size_t>(length)
                                                                            : message.size() - 1U)
                       : 0U;
        if (message_length > 0U) {
            static_cast<void>(logger_.write(arpg::logging::LogSeverity::warning, "runtime",
                                            std::string_view{message.data(), message_length}));
        }
    }

  private:
    ClientOptions options_{};
    arpg::platform::IPlatform& platform_;
    arpg::renderer::Renderer* renderer_{nullptr};
    arpg::renderer::GpuMeshHandle mesh_{};
    arpg::renderer::GpuTextureHandle texture_{};
    arpg::logging::Logger& logger_;
    std::uint64_t presented_frames_{0U};
};

[[nodiscard]] auto parse_options(const int argument_count, char** const arguments, ClientOptions& options) -> bool {
    if (argument_count == 1) {
        return true;
    }
    if (argument_count != 2) {
        return false;
    }
    const std::string_view argument{arguments[1]};
    constexpr std::array prefixes{
        std::pair{std::string_view{"--smoke-ticks="}, SmokeMode::ticks_with_renderer},
        std::pair{std::string_view{"--smoke-presented-frames="}, SmokeMode::presented_frames},
        std::pair{std::string_view{"--resize-smoke-presented-frames="}, SmokeMode::resize_presented_frames},
        std::pair{std::string_view{"--platform-smoke-ticks="}, SmokeMode::platform_only_ticks},
    };
    const auto found = std::find_if(prefixes.begin(), prefixes.end(), [argument](const auto& candidate) {
        return argument.starts_with(candidate.first);
    });
    if (found == prefixes.end()) {
        return false;
    }
    const auto value = argument.substr(found->first.size());
    const auto [position, error] = std::from_chars(value.data(), value.data() + value.size(), options.limit);
    if (error != std::errc{} || position != value.data() + value.size() || options.limit == 0U) {
        return false;
    }
    options.smoke_mode = found->second;
    return true;
}

template <std::size_t Size>
[[nodiscard]] auto bounded_message_length(const int length, const std::array<char, Size>&) noexcept -> std::size_t {
    if (length <= 0) {
        return 0U;
    }
    const auto converted_length = static_cast<std::size_t>(length);
    return converted_length < Size ? converted_length : Size - 1U;
}

[[nodiscard]] auto make_proof_mesh() -> arpg::assets::MeshAsset {
    arpg::assets::MeshAsset mesh;
    mesh.vertices = {
        {.position = {-0.5F, -0.5F, 0.0F}, .normal = {0.2F, 0.3F, 1.0F}, .uv = {0.0F, 0.0F}},
        {.position = {0.5F, -0.5F, 0.0F}, .normal = {1.0F, 0.3F, 0.2F}, .uv = {1.0F, 0.0F}},
        {.position = {0.0F, 0.5F, 0.0F}, .normal = {0.2F, 1.0F, 0.3F}, .uv = {0.5F, 1.0F}},
    };
    mesh.indices = {0U, 1U, 2U};
    mesh.submeshes = {{.first_index = 0U, .index_count = 3U}};
    mesh.bounds_min = {-0.5F, -0.5F, 0.0F};
    mesh.bounds_max = {0.5F, 0.5F, 0.0F};
    return mesh;
}

} // namespace

auto main(const int argument_count, char** const arguments) -> int {
    ClientOptions options{};
    if (!parse_options(argument_count, arguments, options)) {
        std::fprintf(stderr, "Usage: arpg_client [--smoke-ticks=N|--smoke-presented-frames=N|"
                             "--resize-smoke-presented-frames=N|--platform-smoke-ticks=N]\n");
        return 2;
    }

    try {
        arpg::runtime::SteadyClock clock;
        arpg::logging::ConsoleSink console_sink;
        arpg::logging::Logger logger{clock};
        static_cast<void>(logger.add_sink(console_sink));
        arpg::diagnostics::TimingAccumulator frame_times;
        arpg::diagnostics::TimingAccumulator fixed_tick_times;
        auto platform_result = arpg::platform::create_desktop_platform();
        if (!platform_result.succeeded()) {
            static_cast<void>(logger.write(arpg::logging::LogSeverity::error, "platform", platform_result.error));
            return 1;
        }
        auto platform = std::move(platform_result.platform);
        std::unique_ptr<arpg::renderer::Renderer> renderer;
        arpg::renderer::GpuMeshHandle gpu_mesh;
        arpg::renderer::GpuTextureHandle gpu_texture;
        if (options.smoke_mode != SmokeMode::platform_only_ticks) {
            auto asset_store = std::make_shared<arpg::assets::DirectoryAssetStore>(ARPG_M5_CLIENT_ASSET_ROOT);
            const auto catalog = arpg::assets::read_catalog(*asset_store);
            if (!catalog) {
                static_cast<void>(logger.write(arpg::logging::LogSeverity::error, "assets", catalog.error().message));
                return 1;
            }
            arpg::assets::AssetManager assets{catalog.value(), asset_store};
            const auto vertex_id = arpg::assets::parse_asset_id("11111111-1111-4111-8111-111111111111").value();
            const auto fragment_id = arpg::assets::parse_asset_id("22222222-2222-4222-8222-222222222222").value();
            const auto vertex = assets.load<arpg::assets::ShaderAsset>(vertex_id);
            const auto fragment = assets.load<arpg::assets::ShaderAsset>(fragment_id);
            if (!vertex || !fragment) {
                static_cast<void>(logger.write(arpg::logging::LogSeverity::error, "assets",
                                               "cooked client shaders could not be loaded"));
                return 1;
            }
            auto renderer_result = arpg::renderer::create_renderer({
                .platform = *platform,
                .logger = logger,
                .shaders = {.vertex = assets.get(vertex.value())->spirv,
                            .fragment = assets.get(fragment.value())->spirv},
            });
            if (!renderer_result.succeeded()) {
                static_cast<void>(logger.write(arpg::logging::LogSeverity::error, "renderer", renderer_result.message));
                return 1;
            }
            renderer = std::move(renderer_result.renderer);
            auto proof_mesh = make_proof_mesh();
            const auto mesh_payload = arpg::assets::serialize_payload(proof_mesh);
            const auto mesh_id = arpg::assets::parse_asset_id("66666666-6666-4666-8666-666666666666").value();
            const auto mesh_upload =
                renderer->upload_mesh(mesh_id, arpg::assets::sha256(mesh_payload.value()), proof_mesh);
            arpg::assets::TextureAsset proof_texture{
                .width = 1U,
                .height = 1U,
                .colour_space = arpg::assets::ColourSpace::srgb,
                .alpha_mode = arpg::assets::AlphaMode::opaque,
                .rgba8 = {255U, 255U, 255U, 255U},
            };
            const auto texture_payload = arpg::assets::serialize_payload(proof_texture);
            const auto texture_id = arpg::assets::parse_asset_id("77777777-7777-4777-8777-777777777777").value();
            const auto texture_upload =
                renderer->upload_texture(texture_id, arpg::assets::sha256(texture_payload.value()), proof_texture);
            if (!mesh_upload || !texture_upload) {
                static_cast<void>(logger.write(arpg::logging::LogSeverity::error, "renderer",
                                               mesh_upload ? texture_upload.message : mesh_upload.message));
                return 1;
            }
            gpu_mesh = mesh_upload.handle;
            gpu_texture = texture_upload.handle;
        }
        Client client{options, *platform, renderer.get(), gpu_mesh, gpu_texture, logger};
        arpg::runtime::RunResult result{};
        {
            arpg::runtime::RuntimeLoop loop{
                clock,
                *platform,
                client,
                {},
                {.clock = &clock, .frame_times = &frame_times, .fixed_tick_times = &fixed_tick_times},
            };
            result = loop.run();
        }
        const auto frame_summary = frame_times.summary();
        const auto fixed_tick_summary = fixed_tick_times.summary();
        std::array<char, 256U> message{};
        const auto length = std::snprintf(
            message.data(), message.size(),
            "exit=%u ticks=%llu frames=%llu discarded=%llu frame_samples=%llu tick_samples=%llu",
            static_cast<unsigned int>(result.reason), static_cast<unsigned long long>(result.completed_ticks),
            static_cast<unsigned long long>(result.rendered_frames),
            static_cast<unsigned long long>(result.discarded_ticks),
            static_cast<unsigned long long>(frame_summary.sample_count),
            static_cast<unsigned long long>(fixed_tick_summary.sample_count));
        const auto message_length = bounded_message_length(length, message);
        if (message_length > 0U) {
            static_cast<void>(logger.write(arpg::logging::LogSeverity::info, "runtime",
                                           std::string_view{message.data(), message_length}));
        }
        bool renderer_smoke_passed = true;
        if (renderer != nullptr) {
            const auto renderer_statistics = renderer->statistics();
            if (options.smoke_mode == SmokeMode::resize_presented_frames) {
                renderer_smoke_passed = renderer_statistics.swapchain_recreations > 0U;
            }
            std::array<char, 256U> renderer_message{};
            const auto renderer_length = std::snprintf(
                renderer_message.data(), renderer_message.size(),
                "submitted=%llu presented=%llu recreations=%llu validation_errors=%llu cpu_allocations=%llu "
                "gpu_allocations=%llu",
                static_cast<unsigned long long>(renderer_statistics.submitted_frames),
                static_cast<unsigned long long>(renderer_statistics.presented_frames),
                static_cast<unsigned long long>(renderer_statistics.swapchain_recreations),
                static_cast<unsigned long long>(renderer_statistics.validation_errors),
                static_cast<unsigned long long>(renderer_statistics.renderer_cpu_allocations),
                static_cast<unsigned long long>(renderer_statistics.gpu_allocations));
            const auto renderer_message_length = bounded_message_length(renderer_length, renderer_message);
            if (renderer_message_length > 0U) {
                static_cast<void>(logger.write(arpg::logging::LogSeverity::info, "renderer",
                                               std::string_view{renderer_message.data(), renderer_message_length}));
            }
        }
        return !renderer_smoke_passed || result.reason == arpg::runtime::RunExitReason::client_failure ||
                       result.reason == arpg::runtime::RunExitReason::platform_failure ||
                       result.reason == arpg::runtime::RunExitReason::input_overflow ||
                       result.reason == arpg::runtime::RunExitReason::clock_regression ||
                       result.reason == arpg::runtime::RunExitReason::tick_index_exhausted
                   ? 1
                   : 0;
    } catch (const std::exception& exception) {
        std::fprintf(stderr, "Unhandled runtime exception: %s\n", exception.what());
        return 1;
    }
}
