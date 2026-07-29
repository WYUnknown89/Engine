#include "arpg/logging/logger.hpp"
#include "arpg/platform/desktop_platform.hpp"
#include "arpg/renderer/renderer.hpp"
#include "arpg/time/monotonic_clock.hpp"
#include "m5_renderer_fixtures.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>

namespace {

constexpr std::uint64_t warmup_frames = 120U;
constexpr std::uint64_t frames_per_sample = 120U;
constexpr std::size_t sample_count = 9U;

[[nodiscard]] auto compiler_name() noexcept -> const char* {
#if defined(__clang__)
    return "clang-" __clang_version__;
#elif defined(__GNUC__)
    return "gcc-" __VERSION__;
#elif defined(_MSC_VER)
    return "msvc";
#else
    return "unknown";
#endif
}

[[nodiscard]] auto build_name() noexcept -> const char* {
#if defined(NDEBUG)
    return "Release";
#else
    return "Debug";
#endif
}

[[nodiscard]] auto render_presentations(arpg::platform::IDesktopPlatform& platform, arpg::renderer::Renderer& renderer,
                                        const arpg::renderer::GpuMeshHandle mesh,
                                        const arpg::renderer::GpuTextureHandle texture,
                                        const std::uint64_t count) -> bool {
    const auto initial = renderer.statistics().presented_frames;
    std::uint64_t attempts = 0U;
    while (renderer.statistics().presented_frames - initial < count && attempts < count * 10U) {
        platform.poll_events();
        const auto state = platform.state();
        if (platform.failed() || state.close_requested) {
            return false;
        }
        if (state.suspended()) {
            platform.wait_events();
            continue;
        }
        const auto aspect =
            static_cast<float>(state.framebuffer_extent.width) / static_cast<float>(state.framebuffer_extent.height);
        if (renderer.render({.camera = arpg::renderer::make_m4_smoke_camera(aspect), .mesh = mesh, .texture = texture})
                .disposition == arpg::renderer::FrameDisposition::fatal_error) {
            return false;
        }
        ++attempts;
    }
    return renderer.statistics().presented_frames - initial == count;
}

} // namespace

auto run_benchmark() -> int {
    arpg::time::SteadyClock clock;
    arpg::logging::Logger logger{clock, arpg::logging::LogSeverity::error};
    auto platform_result = arpg::platform::create_desktop_platform();
    if (!platform_result.succeeded()) {
        std::fprintf(stderr, "platform_error=%s\n", platform_result.error.c_str());
        return 1;
    }
    auto platform = std::move(platform_result.platform);
    arpg::tests::m5::RendererProofAssets proof_assets;
    auto renderer_result = arpg::renderer::create_renderer({
        .platform = *platform,
        .logger = logger,
        .shaders = proof_assets.shader_views(),
    });
    if (!renderer_result.succeeded()) {
        std::fprintf(stderr, "renderer_error=%s\n", renderer_result.message.c_str());
        return 1;
    }
    auto renderer = std::move(renderer_result.renderer);
    const auto [mesh, texture] = proof_assets.upload(*renderer);
    if (!render_presentations(*platform, *renderer, mesh, texture, warmup_frames)) {
        std::fprintf(stderr, "warmup_failed=%.*s\n", static_cast<int>(renderer->last_error().size()),
                     renderer->last_error().data());
        return 1;
    }
    const auto before = renderer->statistics();
    std::array<std::uint64_t, sample_count> durations{};
    for (auto& duration : durations) {
        const auto start = std::chrono::steady_clock::now();
        if (!render_presentations(*platform, *renderer, mesh, texture, frames_per_sample)) {
            std::fprintf(stderr, "measured_batch_failed=true\n");
            return 1;
        }
        duration = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
    }
    const auto after = renderer->statistics();
    const auto info = renderer->info();
    std::sort(durations.begin(), durations.end());
    const auto median = durations[durations.size() / 2U];
    const auto p95 = durations.back();
    const auto measured_presentations = after.presented_frames - before.presented_frames;
    const auto expected_presentations = frames_per_sample * sample_count;
    const auto cpu_allocations = after.renderer_cpu_allocations - before.renderer_cpu_allocations;
    const auto gpu_allocations = after.gpu_allocations - before.gpu_allocations;
    const auto median_presentations_per_second =
        static_cast<double>(frames_per_sample) * 1'000'000'000.0 / static_cast<double>(median);
    const auto passed = measured_presentations == expected_presentations &&
                        after.validation_errors == before.validation_errors && cpu_allocations == 0U &&
                        gpu_allocations == 0U;
    std::printf("m4_renderer_benchmark compiler=%s build=%s device=\"%s\" api=%u driver=%u "
                "surface_format=%u present_mode=%u swapchain_images=%u frame_slots=%u "
                "warmup_presentations=%llu frames_per_sample=%llu samples=%zu "
                "measured_presentations=%llu expected_presentations=%llu presentations_verified=%s "
                "median_batch_ns=%llu p95_batch_ns=%llu median_ns_per_presented_frame=%.3f "
                "median_presentations_per_second=%.3f "
                "validation_errors=%llu measured_cpu_allocations=%llu measured_gpu_allocations=%llu passed=%s\n",
                compiler_name(), build_name(), info.device_name.data(), info.api_version, info.driver_version,
                info.surface_format, info.present_mode, info.swapchain_image_count, info.frame_slot_count,
                static_cast<unsigned long long>(warmup_frames), static_cast<unsigned long long>(frames_per_sample),
                sample_count, static_cast<unsigned long long>(measured_presentations),
                static_cast<unsigned long long>(expected_presentations),
                measured_presentations == expected_presentations ? "true" : "false",
                static_cast<unsigned long long>(median), static_cast<unsigned long long>(p95),
                static_cast<double>(median) / static_cast<double>(frames_per_sample), median_presentations_per_second,
                static_cast<unsigned long long>(after.validation_errors - before.validation_errors),
                static_cast<unsigned long long>(cpu_allocations), static_cast<unsigned long long>(gpu_allocations),
                passed ? "true" : "false");
    return passed ? 0 : 1;
}

auto main() -> int {
    try {
        return run_benchmark();
    } catch (const std::exception& exception) {
        std::fprintf(stderr, "unexpected_exception=%s\n", exception.what());
    } catch (...) {
        std::fprintf(stderr, "unexpected_exception=unknown\n");
    }
    return 1;
}
