#include "arpg/logging/logger.hpp"
#include "arpg/platform/desktop_platform.hpp"
#include "arpg/renderer/renderer.hpp"
#include "arpg/time/monotonic_clock.hpp"
#include "m5_renderer_fixtures.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <limits>
#include <memory>
#include <new>
#include <utility>
#if defined(_MSC_VER)
#include <Windows.h>
#include <intrin.h>
#include <malloc.h>
#else
#include <dlfcn.h>
#endif

namespace {

std::atomic_bool tracking{false};
std::atomic_size_t process_allocation_count{0U};
std::atomic_size_t project_allocation_count{0U};

[[nodiscard]] auto allocation_is_from_project(const void* const caller) noexcept -> bool {
#if defined(_MSC_VER)
    constexpr auto flags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
    HMODULE caller_module = nullptr;
    HMODULE project_module = nullptr;
    const auto* const project_address = reinterpret_cast<const wchar_t*>(&project_allocation_count);
    const auto* const caller_address = reinterpret_cast<const wchar_t*>(caller);
    return GetModuleHandleExW(flags, project_address, &project_module) != 0 &&
           GetModuleHandleExW(flags, caller_address, &caller_module) != 0 && caller_module == project_module;
#else
    Dl_info project_info{};
    Dl_info caller_info{};
    return dladdr(&project_allocation_count, &project_info) != 0 && dladdr(caller, &caller_info) != 0 &&
           project_info.dli_fbase == caller_info.dli_fbase;
#endif
}

void observe_allocation(const void* const caller) noexcept {
    if (tracking.load(std::memory_order_relaxed)) {
        static_cast<void>(process_allocation_count.fetch_add(1U, std::memory_order_relaxed));
        if (allocation_is_from_project(caller)) {
            static_cast<void>(project_allocation_count.fetch_add(1U, std::memory_order_relaxed));
        }
    }
}

[[nodiscard]] auto allocate(const std::size_t requested_size, const void* const caller) -> void* {
    observe_allocation(caller);
    const auto size = requested_size == 0U ? 1U : requested_size;
    if (void* const memory = std::malloc(size); memory != nullptr) {
        return memory;
    }
    throw std::bad_alloc{};
}

struct AlignedAllocationRequest {
    std::size_t size{0U};
    std::size_t alignment{0U};
};

[[nodiscard]] auto allocate_aligned(const AlignedAllocationRequest request, const void* const caller) -> void* {
    observe_allocation(caller);
    const auto size = request.size == 0U ? 1U : request.size;
#if defined(_MSC_VER)
    if (void* const memory = _aligned_malloc(size, request.alignment); memory != nullptr) {
        return memory;
    }
#else
    if (size > std::numeric_limits<std::size_t>::max() - (request.alignment - 1U)) {
        throw std::bad_alloc{};
    }
    const auto aligned_size = (size + request.alignment - 1U) / request.alignment * request.alignment;
    if (void* const memory = std::aligned_alloc(request.alignment, aligned_size); memory != nullptr) {
        return memory;
    }
#endif
    throw std::bad_alloc{};
}

void deallocate_aligned(void* const memory) noexcept {
#if defined(_MSC_VER)
    _aligned_free(memory);
#else
    std::free(memory);
#endif
}

[[nodiscard]] auto warm_up(arpg::platform::IDesktopPlatform& platform, arpg::renderer::Renderer& renderer,
                           const arpg::renderer::GpuMeshHandle mesh, const arpg::renderer::GpuTextureHandle texture,
                           const std::uint64_t presentations) -> bool {
    const auto initial = renderer.statistics().presented_frames;
    std::uint64_t attempts = 0U;
    while (renderer.statistics().presented_frames - initial < presentations && attempts < presentations * 10U) {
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
    return renderer.statistics().presented_frames - initial == presentations;
}

} // namespace

void* operator new(const std::size_t size) {
#if defined(_MSC_VER)
    return allocate(size, _ReturnAddress());
#else
    return allocate(size, __builtin_extract_return_addr(__builtin_return_address(0)));
#endif
}
void* operator new[](const std::size_t size) {
#if defined(_MSC_VER)
    return allocate(size, _ReturnAddress());
#else
    return allocate(size, __builtin_extract_return_addr(__builtin_return_address(0)));
#endif
}
void* operator new(const std::size_t size, const std::align_val_t alignment) {
#if defined(_MSC_VER)
    return allocate_aligned({.size = size, .alignment = static_cast<std::size_t>(alignment)}, _ReturnAddress());
#else
    return allocate_aligned({.size = size, .alignment = static_cast<std::size_t>(alignment)},
                            __builtin_extract_return_addr(__builtin_return_address(0)));
#endif
}
void* operator new[](const std::size_t size, const std::align_val_t alignment) {
#if defined(_MSC_VER)
    return allocate_aligned({.size = size, .alignment = static_cast<std::size_t>(alignment)}, _ReturnAddress());
#else
    return allocate_aligned({.size = size, .alignment = static_cast<std::size_t>(alignment)},
                            __builtin_extract_return_addr(__builtin_return_address(0)));
#endif
}
void operator delete(void* const memory) noexcept { std::free(memory); }
void operator delete[](void* const memory) noexcept { std::free(memory); }
void operator delete(void* const memory, const std::size_t) noexcept { std::free(memory); }
void operator delete[](void* const memory, const std::size_t) noexcept { std::free(memory); }
void operator delete(void* const memory, const std::align_val_t) noexcept { deallocate_aligned(memory); }
void operator delete[](void* const memory, const std::align_val_t) noexcept { deallocate_aligned(memory); }
void operator delete(void* const memory, const std::size_t, const std::align_val_t) noexcept {
    deallocate_aligned(memory);
}
void operator delete[](void* const memory, const std::size_t, const std::align_val_t) noexcept {
    deallocate_aligned(memory);
}

auto run_test() -> int {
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
    constexpr std::uint64_t warmup_presentations = 120U;
    constexpr std::uint64_t measured_presentations = 120U;
    if (!warm_up(*platform, *renderer, mesh, texture, warmup_presentations)) {
        std::fprintf(stderr, "warmup_failed=true\n");
        return 1;
    }

    const auto state = platform->state();
    if (state.suspended()) {
        std::fprintf(stderr, "stable_swapchain_unavailable=true\n");
        return 1;
    }
    const auto aspect =
        static_cast<float>(state.framebuffer_extent.width) / static_cast<float>(state.framebuffer_extent.height);
    const arpg::renderer::FrameInput input{
        .camera = arpg::renderer::make_m4_smoke_camera(aspect), .mesh = mesh, .texture = texture};
    const auto before = renderer->statistics();
    process_allocation_count.store(0U, std::memory_order_relaxed);
    project_allocation_count.store(0U, std::memory_order_relaxed);
    bool frames_succeeded = true;
    for (std::uint64_t frame = 0U; frame < measured_presentations; ++frame) {
        tracking.store(true, std::memory_order_relaxed);
        const auto result = renderer->render(input);
        tracking.store(false, std::memory_order_relaxed);
        if (result.disposition != arpg::renderer::FrameDisposition::presented || result.swapchain_recreated) {
            frames_succeeded = false;
            break;
        }
    }
    tracking.store(false, std::memory_order_relaxed);
    const auto after = renderer->statistics();
    const auto process_allocations = process_allocation_count.load(std::memory_order_relaxed);
    const auto project_allocations = project_allocation_count.load(std::memory_order_relaxed);
    const auto renderer_cpu_allocations = after.renderer_cpu_allocations - before.renderer_cpu_allocations;
    const auto gpu_allocations = after.gpu_allocations - before.gpu_allocations;
    const auto presentations = after.presented_frames - before.presented_frames;
    const auto passed = frames_succeeded && presentations == measured_presentations && project_allocations == 0U &&
                        renderer_cpu_allocations == 0U && gpu_allocations == 0U &&
                        after.validation_errors == before.validation_errors;
    std::printf(
        "m4_renderer_allocation_tests warmup_presentations=%llu measured_render_calls=%llu "
        "presented=%llu process_cpp_allocations=%zu project_cpp_allocations=%zu "
        "renderer_pmr_allocations=%llu "
        "gpu_allocations=%llu validation_errors=%llu stable_swapchain=true passed=%s\n",
        static_cast<unsigned long long>(warmup_presentations), static_cast<unsigned long long>(measured_presentations),
        static_cast<unsigned long long>(presentations), process_allocations, project_allocations,
        static_cast<unsigned long long>(renderer_cpu_allocations), static_cast<unsigned long long>(gpu_allocations),
        static_cast<unsigned long long>(after.validation_errors - before.validation_errors), passed ? "true" : "false");
    return passed ? 0 : 1;
}

auto main() -> int {
    try {
        return run_test();
    } catch (const std::exception& exception) {
        tracking.store(false, std::memory_order_relaxed);
        std::fprintf(stderr, "unexpected_exception=%s\n", exception.what());
    } catch (...) {
        tracking.store(false, std::memory_order_relaxed);
        std::fprintf(stderr, "unexpected_exception=unknown\n");
    }
    return 1;
}
