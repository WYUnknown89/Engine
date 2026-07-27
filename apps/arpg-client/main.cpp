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
           arpg::logging::Logger& logger) noexcept
        : options_(options), platform_(platform), renderer_(renderer), logger_(logger) {}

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
        const auto result = renderer_->render({.camera = arpg::renderer::make_m4_smoke_camera(aspect)});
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
        if (options.smoke_mode != SmokeMode::platform_only_ticks) {
            auto renderer_result = arpg::renderer::create_renderer({
                .platform = *platform,
                .logger = logger,
                .shaders = {.vertex = ARPG_M4_VERTEX_SHADER_PATH, .fragment = ARPG_M4_FRAGMENT_SHADER_PATH},
            });
            if (!renderer_result.succeeded()) {
                static_cast<void>(logger.write(arpg::logging::LogSeverity::error, "renderer", renderer_result.message));
                return 1;
            }
            renderer = std::move(renderer_result.renderer);
        }
        Client client{options, *platform, renderer.get(), logger};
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
