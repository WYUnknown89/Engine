#include "arpg/logging/logger.hpp"
#include "arpg/platform/desktop_platform.hpp"
#include "arpg/renderer/renderer.hpp"
#include "arpg/time/monotonic_clock.hpp"
#include "detail/renderer_test_hooks.hpp"
#include "m5_renderer_fixtures.hpp"

#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <vector>

auto run_test() -> int {
    using arpg::renderer::detail::testing::fail_next_recreation_allocation_at;
    using arpg::renderer::detail::testing::force_next_swapchain_recreation;
    using arpg::renderer::detail::testing::RecreationAllocationPoint;
    using arpg::renderer::detail::testing::reset_swapchain_lifetime_observations;
    using arpg::renderer::detail::testing::swapchain_lifetime_observations;

    reset_swapchain_lifetime_observations();
    arpg::time::SteadyClock clock;
    arpg::logging::Logger logger{clock, arpg::logging::LogSeverity::warning};
    auto platform_result = arpg::platform::create_desktop_platform();
    if (!platform_result.succeeded()) {
        std::fprintf(stderr, "platform_error=%s\n", platform_result.error.c_str());
        return 1;
    }
    auto platform = std::move(platform_result.platform);
    arpg::tests::m5::RendererProofAssets proof_assets;
    const std::vector<std::uint32_t> invalid_shader{0x07230203U};
    auto shader_failure = arpg::renderer::create_renderer({
        .platform = *platform,
        .logger = logger,
        .shaders = {.vertex = invalid_shader, .fragment = proof_assets.fragment_shader},
    });
    if (shader_failure.succeeded() || shader_failure.error != arpg::renderer::RendererError::shader_failure ||
        shader_failure.message.empty()) {
        std::fprintf(stderr, "missing_shader_failure_contract=false\n");
        return 1;
    }
    const auto partial_initialization = swapchain_lifetime_observations();
    const auto partial_cleanup_verified =
        partial_initialization.swapchains_created > 0U &&
        partial_initialization.swapchains_created == partial_initialization.swapchains_destroyed &&
        partial_initialization.image_resource_sets_created == partial_initialization.image_resource_sets_destroyed;
    if (!partial_cleanup_verified) {
        std::fprintf(stderr, "partial_initialization_cleanup=false\n");
        return 1;
    }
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
    const auto duplicate = proof_assets.upload(*renderer);
    if (duplicate.first != mesh || duplicate.second != texture) {
        std::fprintf(stderr, "gpu_upload_cache_contract=false\n");
        return 1;
    }
    arpg::assets::Sha256Digest conflicting_digest{};
    conflicting_digest.bytes[0U] = 1U;
    const auto mesh_conflict =
        renderer->upload_mesh(arpg::assets::parse_asset_id("66666666-6666-4666-8666-666666666666").value(),
                              conflicting_digest, proof_assets.mesh);
    const auto texture_conflict =
        renderer->upload_texture(arpg::assets::parse_asset_id("77777777-7777-4777-8777-777777777777").value(),
                                 conflicting_digest, proof_assets.texture);
    auto invalid_mesh = proof_assets.mesh;
    invalid_mesh.indices[0U] = 99U;
    const auto invalid_upload = renderer->upload_mesh(
        arpg::assets::parse_asset_id("88888888-8888-4888-8888-888888888888").value(), conflicting_digest, invalid_mesh);
    const auto resource_cache_verified =
        !mesh_conflict && mesh_conflict.error == arpg::renderer::RendererError::resource_conflict &&
        !texture_conflict && texture_conflict.error == arpg::renderer::RendererError::resource_conflict &&
        !invalid_upload && invalid_upload.error == arpg::renderer::RendererError::invalid_configuration;
    if (!resource_cache_verified) {
        std::fprintf(stderr, "gpu_upload_conflict_or_validation_contract=false\n");
        return 1;
    }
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
        const auto result = renderer->render(
            {.camera = arpg::renderer::make_m4_smoke_camera(aspect), .mesh = mesh, .texture = texture});
        if (result.disposition == arpg::renderer::FrameDisposition::fatal_error) {
            std::fprintf(stderr, "frame_error=%.*s\n", static_cast<int>(renderer->last_error().size()),
                         renderer->last_error().data());
            return 1;
        }
        ++attempts;
    }
    const auto statistics = renderer->statistics();
    const auto info = renderer->info();
    const auto before_failure = swapchain_lifetime_observations();
    fail_next_recreation_allocation_at(RecreationAllocationPoint::swapchain_image_handles);
    force_next_swapchain_recreation();
    const auto state = platform->state();
    const auto aspect =
        static_cast<float>(state.framebuffer_extent.width) / static_cast<float>(state.framebuffer_extent.height);
    const auto allocation_failure_result =
        renderer->render({.camera = arpg::renderer::make_m4_smoke_camera(aspect), .mesh = mesh, .texture = texture});
    const auto after_failure = swapchain_lifetime_observations();
    const auto allocation_failure_verified =
        allocation_failure_result.disposition == arpg::renderer::FrameDisposition::fatal_error &&
        allocation_failure_result.error == arpg::renderer::RendererError::resource_failure &&
        after_failure.swapchains_created == before_failure.swapchains_created + 1U &&
        after_failure.swapchains_destroyed == before_failure.swapchains_destroyed + 1U &&
        after_failure.image_resource_sets_created == before_failure.image_resource_sets_created &&
        after_failure.image_resource_sets_destroyed == before_failure.image_resource_sets_destroyed;
    renderer->shutdown();
    renderer->shutdown();
    renderer.reset();
    const auto after_shutdown = swapchain_lifetime_observations();
    const auto lifetime_balanced =
        after_shutdown.swapchains_created == after_shutdown.swapchains_destroyed &&
        after_shutdown.image_resource_sets_created == after_shutdown.image_resource_sets_destroyed &&
        after_shutdown.swapchains_destroyed == after_failure.swapchains_destroyed + 1U;
#if ARPG_ENABLE_ASSERTIONS
    const auto validation_ok = statistics.validation_enabled;
#else
    const auto validation_ok = true;
#endif
    const auto passed = statistics.presented_frames == expected_presentations && statistics.validation_errors == 0U &&
                        validation_ok && partial_cleanup_verified && resource_cache_verified &&
                        allocation_failure_verified && lifetime_balanced;
    std::printf("m4_vulkan_integration device=\"%s\" api=%u shader_failure_verified=true "
                "partial_cleanup_verified=%s resource_cache_verified=%s "
                "recreation_allocation_failure_verified=%s lifetime_balanced=%s "
                "submitted=%llu presented=%llu "
                "expected_presented=%llu "
                "validation_enabled=%s validation_errors=%llu cpu_allocations=%llu gpu_allocations=%llu passed=%s\n",
                info.device_name.data(), info.api_version, partial_cleanup_verified ? "true" : "false",
                resource_cache_verified ? "true" : "false", allocation_failure_verified ? "true" : "false",
                lifetime_balanced ? "true" : "false", static_cast<unsigned long long>(statistics.submitted_frames),
                static_cast<unsigned long long>(statistics.presented_frames),
                static_cast<unsigned long long>(expected_presentations),
                statistics.validation_enabled ? "true" : "false",
                static_cast<unsigned long long>(statistics.validation_errors),
                static_cast<unsigned long long>(statistics.renderer_cpu_allocations),
                static_cast<unsigned long long>(statistics.gpu_allocations), passed ? "true" : "false");
    return passed ? 0 : 1;
}

auto main() -> int {
    try {
        return run_test();
    } catch (const std::exception& exception) {
        std::fprintf(stderr, "unexpected_exception=%s\n", exception.what());
    } catch (...) {
        std::fprintf(stderr, "unexpected_exception=unknown\n");
    }
    return 1;
}
