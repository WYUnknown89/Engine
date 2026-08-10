#include "arpg/assets/asset_manager.hpp"
#include "arpg/assets/store.hpp"
#include "arpg/logging/console_sink.hpp"
#include "arpg/logging/logger.hpp"
#include "arpg/platform/desktop_platform.hpp"
#include "arpg/renderer/renderer.hpp"
#include "arpg/time/monotonic_clock.hpp"
#include "arpg/tools/asset_compiler.hpp"
#include "detail/renderer_test_hooks.hpp"
#include "m5_asset_fixtures.hpp"

#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>

namespace {

[[nodiscard]] auto run_test() -> int {
    using arpg::renderer::detail::testing::reset_swapchain_lifetime_observations;
    using arpg::renderer::detail::testing::swapchain_lifetime_observations;

    arpg::tests::m5::FixtureTree fixture;
    fixture.populate_renderer_types();
    const auto cook = arpg::tools::cook_assets(fixture.source, fixture.compiled);
    if (!cook) {
        std::fprintf(stderr, "cook_error=%s\n", cook.error().message.c_str());
        return 1;
    }
    auto store = std::make_shared<arpg::assets::DirectoryAssetStore>(fixture.compiled);
    const auto catalog = arpg::assets::read_catalog(*store);
    if (!catalog) {
        std::fprintf(stderr, "catalog_error=%s\n", catalog.error().message.c_str());
        return 1;
    }
    arpg::assets::AssetManager assets{catalog.value(), store};
    const auto vertex_id = arpg::assets::parse_asset_id("11111111-1111-4111-8111-111111111111").value();
    const auto mesh_id = arpg::assets::parse_asset_id("22222222-2222-4222-8222-222222222222").value();
    const auto texture_id = arpg::assets::parse_asset_id("33333333-3333-4333-8333-333333333333").value();
    const auto fragment_id = arpg::assets::parse_asset_id("66666666-6666-4666-8666-666666666666").value();
    const auto vertex = assets.load<arpg::assets::ShaderAsset>(vertex_id);
    const auto fragment = assets.load<arpg::assets::ShaderAsset>(fragment_id);
    const auto mesh = assets.load<arpg::assets::MeshAsset>(mesh_id);
    const auto texture = assets.load<arpg::assets::TextureAsset>(texture_id);
    if (!vertex || !fragment || !mesh || !texture) {
        std::fprintf(stderr, "typed_asset_load=false\n");
        return 1;
    }

    arpg::time::SteadyClock clock;
    arpg::logging::Logger logger{clock, arpg::logging::LogSeverity::error};
    auto platform_result = arpg::platform::create_desktop_platform();
    if (!platform_result.succeeded()) {
        std::fprintf(stderr, "platform_error=%s\n", platform_result.error.c_str());
        return 1;
    }
    auto platform = std::move(platform_result.platform);
    reset_swapchain_lifetime_observations();
    auto renderer_result = arpg::renderer::create_renderer({
        .platform = *platform,
        .logger = logger,
        .shaders = {.vertex = assets.get(vertex.value())->spirv, .fragment = assets.get(fragment.value())->spirv},
    });
    if (!renderer_result.succeeded()) {
        std::fprintf(stderr, "renderer_error=%s\n", renderer_result.message.c_str());
        return 1;
    }
    auto renderer = std::move(renderer_result.renderer);
    const auto mesh_record = catalog.value().find(mesh_id);
    const auto texture_record = catalog.value().find(texture_id);
    const auto mesh_upload = renderer->upload_mesh(mesh_id, mesh_record->body_digest, *assets.get(mesh.value()));
    const auto texture_upload =
        renderer->upload_texture(texture_id, texture_record->body_digest, *assets.get(texture.value()));
    const auto duplicate_mesh = renderer->upload_mesh(mesh_id, mesh_record->body_digest, *assets.get(mesh.value()));
    const auto duplicate_texture =
        renderer->upload_texture(texture_id, texture_record->body_digest, *assets.get(texture.value()));
    if (!mesh_upload || !texture_upload || duplicate_mesh.handle != mesh_upload.handle ||
        duplicate_texture.handle != texture_upload.handle) {
        std::fprintf(stderr, "gpu_upload_or_cache=false\n");
        return 1;
    }
    auto conflicting_digest = mesh_record->body_digest;
    conflicting_digest.bytes[0U] ^= 1U;
    const auto conflict = renderer->upload_mesh(mesh_id, conflicting_digest, *assets.get(mesh.value()));
    if (conflict || conflict.error != arpg::renderer::RendererError::resource_conflict) {
        std::fprintf(stderr, "gpu_conflict_contract=false\n");
        return 1;
    }

    constexpr std::uint64_t expected_presentations = 30U;
    std::uint64_t attempts{};
    while (renderer->statistics().presented_frames < expected_presentations &&
           attempts < expected_presentations * 20U) {
        platform->poll_events();
        const auto state = platform->state();
        if (state.close_requested) {
            std::fprintf(stderr, "unexpected_close=true\n");
            return 1;
        }
        if (state.suspended()) {
            platform->wait_events();
            continue;
        }
        const auto aspect =
            static_cast<float>(state.framebuffer_extent.width) / static_cast<float>(state.framebuffer_extent.height);
        const auto frame = renderer->render({.camera = arpg::renderer::make_m4_smoke_camera(aspect),
                                             .mesh = mesh_upload.handle,
                                             .texture = texture_upload.handle});
        if (frame.disposition == arpg::renderer::FrameDisposition::fatal_error) {
            std::fprintf(stderr, "frame_error=%.*s\n", static_cast<int>(renderer->last_error().size()),
                         renderer->last_error().data());
            return 1;
        }
        ++attempts;
    }
    const auto state = platform->state();
    const auto aspect =
        static_cast<float>(state.framebuffer_extent.width) / static_cast<float>(state.framebuffer_extent.height);
    const auto invalid = renderer->render({.camera = arpg::renderer::make_m4_smoke_camera(aspect),
                                           .mesh = arpg::renderer::GpuMeshHandle{},
                                           .texture = texture_upload.handle});
    const auto statistics = renderer->statistics();
    renderer->shutdown();
    const auto after_shutdown_statistics = renderer->statistics();
    renderer.reset();

    auto replacement_result = arpg::renderer::create_renderer({
        .platform = *platform,
        .logger = logger,
        .shaders = {.vertex = assets.get(vertex.value())->spirv, .fragment = assets.get(fragment.value())->spirv},
    });
    if (!replacement_result.succeeded()) {
        std::fprintf(stderr, "replacement_renderer_error=%s\n", replacement_result.message.c_str());
        return 1;
    }
    auto replacement = std::move(replacement_result.renderer);
    const auto replacement_mesh =
        replacement->upload_mesh(mesh_id, mesh_record->body_digest, *assets.get(mesh.value()));
    const auto replacement_texture =
        replacement->upload_texture(texture_id, texture_record->body_digest, *assets.get(texture.value()));
    if (!replacement_mesh || !replacement_texture) {
        std::fprintf(stderr, "replacement_gpu_upload=false\n");
        return 1;
    }
    const auto wrong_owner = replacement->render({.camera = arpg::renderer::make_m4_smoke_camera(aspect),
                                                  .mesh = mesh_upload.handle,
                                                  .texture = texture_upload.handle});
    const auto wrong_owner_rejected = replacement_mesh.handle != mesh_upload.handle &&
                                      replacement_texture.handle != texture_upload.handle &&
                                      wrong_owner.disposition == arpg::renderer::FrameDisposition::fatal_error &&
                                      wrong_owner.error == arpg::renderer::RendererError::invalid_handle;
    replacement->shutdown();
    replacement.reset();

    const auto lifetime = swapchain_lifetime_observations();
    const auto lifetime_balanced = lifetime.swapchains_created == lifetime.swapchains_destroyed &&
                                   lifetime.image_resource_sets_created == lifetime.image_resource_sets_destroyed;
#if ARPG_ENABLE_ASSERTIONS
    const auto validation_ok = statistics.validation_enabled && statistics.validation_errors == 0U;
#else
    const auto validation_ok = statistics.validation_errors == 0U;
#endif
    const auto passed = statistics.presented_frames == expected_presentations && statistics.resident_meshes == 1U &&
                        statistics.resident_textures == 1U && after_shutdown_statistics.resident_meshes == 0U &&
                        after_shutdown_statistics.resident_textures == 0U &&
                        invalid.disposition == arpg::renderer::FrameDisposition::fatal_error &&
                        invalid.error == arpg::renderer::RendererError::invalid_handle && validation_ok &&
                        wrong_owner_rejected && lifetime_balanced;
    std::printf("m5_vulkan_asset_integration cooked_assets=4 imported=%zu written=%zu duplicate_cache=true "
                "conflict_rejected=true invalid_handle_rejected=%s wrong_owner_rejected=%s "
                "presented=%llu validation_errors=%llu "
                "resident_before=1/1 resident_after=%u/%u lifetime_balanced=%s passed=%s\n",
                cook.value().imported, cook.value().written,
                invalid.error == arpg::renderer::RendererError::invalid_handle ? "true" : "false",
                wrong_owner_rejected ? "true" : "false", static_cast<unsigned long long>(statistics.presented_frames),
                static_cast<unsigned long long>(statistics.validation_errors),
                after_shutdown_statistics.resident_meshes, after_shutdown_statistics.resident_textures,
                lifetime_balanced ? "true" : "false", passed ? "true" : "false");
    return passed ? 0 : 1;
}

} // namespace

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
