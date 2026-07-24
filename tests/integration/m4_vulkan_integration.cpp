#include "arpg/logging/logger.hpp"
#include "arpg/platform/desktop_platform.hpp"
#include "arpg/renderer/renderer.hpp"
#include "arpg/time/monotonic_clock.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>

auto main() -> int {
    arpg::time::SteadyClock clock;
    arpg::logging::Logger logger{clock, arpg::logging::LogSeverity::warning};
    auto platform_result = arpg::platform::create_desktop_platform();
    if (!platform_result.succeeded()) {
        std::fprintf(stderr, "platform_error=%s\n", platform_result.error.c_str());
        return 1;
    }
    auto platform = std::move(platform_result.platform);
    const auto missing_shader = std::filesystem::path{ARPG_M4_VERTEX_SHADER_PATH}.concat(".missing");
    auto shader_failure = arpg::renderer::create_renderer({
        .platform = *platform,
        .logger = logger,
        .shaders = {.vertex = missing_shader, .fragment = ARPG_M4_FRAGMENT_SHADER_PATH},
    });
    if (shader_failure.succeeded() || shader_failure.error != arpg::renderer::RendererError::shader_failure ||
        shader_failure.message.empty()) {
        std::fprintf(stderr, "missing_shader_failure_contract=false\n");
        return 1;
    }
    auto renderer_result = arpg::renderer::create_renderer({
        .platform = *platform,
        .logger = logger,
        .shaders = {.vertex = ARPG_M4_VERTEX_SHADER_PATH, .fragment = ARPG_M4_FRAGMENT_SHADER_PATH},
    });
    if (!renderer_result.succeeded()) {
        std::fprintf(stderr, "renderer_error=%s\n", renderer_result.message.c_str());
        return 1;
    }
    auto renderer = std::move(renderer_result.renderer);
    constexpr std::uint64_t expected_presentations = 120U;
    std::uint64_t attempts = 0U;
    while (renderer->statistics().presented_frames < expected_presentations &&
           attempts < expected_presentations * 10U) {
        platform->poll_events();
        const auto state = platform->state();
        if (state.close_requested || platform->failed()) {
            std::fprintf(stderr, "platform_failed_during_render=true\n");
            return 1;
        }
        if (state.suspended()) {
            platform->wait_events();
            continue;
        }
        const auto aspect =
            static_cast<float>(state.framebuffer_extent.width) / static_cast<float>(state.framebuffer_extent.height);
        const auto result = renderer->render({.camera = arpg::renderer::make_m4_smoke_camera(aspect)});
        if (result.disposition == arpg::renderer::FrameDisposition::fatal_error) {
            std::fprintf(stderr, "frame_error=%.*s\n", static_cast<int>(renderer->last_error().size()),
                         renderer->last_error().data());
            return 1;
        }
        ++attempts;
    }
    const auto statistics = renderer->statistics();
    const auto info = renderer->info();
#if ARPG_ENABLE_ASSERTIONS
    const auto validation_ok = statistics.validation_enabled;
#else
    const auto validation_ok = true;
#endif
    const auto passed =
        statistics.presented_frames == expected_presentations && statistics.validation_errors == 0U && validation_ok;
    std::printf("m4_vulkan_integration device=\"%s\" api=%u shader_failure_verified=true "
                "submitted=%llu presented=%llu "
                "expected_presented=%llu "
                "validation_enabled=%s validation_errors=%llu cpu_allocations=%llu gpu_allocations=%llu passed=%s\n",
                info.device_name.data(), info.api_version, static_cast<unsigned long long>(statistics.submitted_frames),
                static_cast<unsigned long long>(statistics.presented_frames),
                static_cast<unsigned long long>(expected_presentations),
                statistics.validation_enabled ? "true" : "false",
                static_cast<unsigned long long>(statistics.validation_errors),
                static_cast<unsigned long long>(statistics.renderer_cpu_allocations),
                static_cast<unsigned long long>(statistics.gpu_allocations), passed ? "true" : "false");
    return passed ? 0 : 1;
}
