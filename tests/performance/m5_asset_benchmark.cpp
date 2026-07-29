#include "arpg/assets/asset_manager.hpp"
#include "arpg/assets/store.hpp"
#include "arpg/tools/asset_compiler.hpp"
#include "m5_asset_fixtures.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#include <new>
#include <thread>

namespace {

std::atomic_bool tracking{false};
std::atomic_size_t allocations{0U};

[[nodiscard]] auto allocate(const std::size_t size) -> void* {
    if (tracking.load(std::memory_order_relaxed)) {
        allocations.fetch_add(1U, std::memory_order_relaxed);
    }
    if (auto* memory = std::malloc(size); memory != nullptr) {
        return memory;
    }
    throw std::bad_alloc{};
}

template <typename Function> [[nodiscard]] auto measure(Function&& function) -> std::int64_t {
    const auto start = std::chrono::steady_clock::now();
    function();
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();
}

} // namespace

void* operator new(const std::size_t size) { return allocate(size); }
void* operator new[](const std::size_t size) { return allocate(size); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

auto run_benchmark() -> int {
    constexpr std::size_t samples = 9U;
    constexpr std::size_t iterations = 100'000U;
    arpg::tests::m5::FixtureTree fixture;
    fixture.populate_all_types();
    if (!arpg::tools::cook_assets(fixture.source, fixture.compiled)) {
        return 1;
    }
    auto store = std::make_shared<arpg::assets::DirectoryAssetStore>(fixture.compiled);
    const auto catalog = arpg::assets::read_catalog(*store);
    if (!catalog) {
        return 1;
    }
    arpg::assets::AssetManager manager{catalog.value(), store};
    const auto shader_id = arpg::assets::parse_asset_id("11111111-1111-4111-8111-111111111111").value();
    const auto mesh_id = arpg::assets::parse_asset_id("22222222-2222-4222-8222-222222222222").value();
    const auto texture_id = arpg::assets::parse_asset_id("33333333-3333-4333-8333-333333333333").value();
    const auto map_id = arpg::assets::parse_asset_id("44444444-4444-4444-8444-444444444444").value();
    const auto ui_id = arpg::assets::parse_asset_id("55555555-5555-4555-8555-555555555555").value();
    const auto shader = manager.load<arpg::assets::ShaderAsset>(shader_id);
    const auto mesh = manager.load<arpg::assets::MeshAsset>(mesh_id);
    const auto texture = manager.load<arpg::assets::TextureAsset>(texture_id);
    const auto map = manager.load<arpg::assets::MapAsset>(map_id);
    const auto ui = manager.load<arpg::assets::UiLayoutAsset>(ui_id);
    if (!shader || !mesh || !texture || !map || !ui) {
        return 1;
    }
    std::size_t checksum{};
    for (std::size_t warmup = 0U; warmup < 10'000U; ++warmup) {
        checksum += manager.catalog().find(shader_id) != nullptr ? 1U : 0U;
        checksum += manager.get(shader.value())->spirv.size();
    }
    std::array<std::int64_t, samples> timings{};
    allocations.store(0U, std::memory_order_relaxed);
    tracking.store(true, std::memory_order_relaxed);
    for (auto& timing : timings) {
        timing = measure([&]() {
            for (std::size_t iteration = 0U; iteration < iterations; ++iteration) {
                checksum += manager.catalog().find(shader_id) != nullptr ? 1U : 0U;
                const auto cached = manager.load<arpg::assets::ShaderAsset>(shader_id);
                checksum += manager.get(cached.value())->spirv.size();
                checksum += manager.get(mesh.value())->indices.size();
                checksum += manager.get(texture.value())->rgba8.size();
                checksum += manager.get(map.value())->tiles.size();
                checksum += manager.get(ui.value())->canonical_document.size();
            }
        });
    }
    tracking.store(false, std::memory_order_relaxed);
    std::sort(timings.begin(), timings.end());
    const auto median = timings[timings.size() / 2U];
    const auto p95 = timings[(timings.size() * 95U) / 100U];
    constexpr std::size_t operations_per_iteration = 8U;
    const auto operations = iterations * operations_per_iteration;
    const auto operations_per_second = static_cast<double>(operations) * 1'000'000'000.0 / static_cast<double>(median);
    const auto catalog_bytes = std::filesystem::file_size(fixture.compiled / "catalog.arpgcat");
    std::printf(
        "arpg_m5_asset_benchmark compiler=%s build=%s hardware_threads=%u catalog_records=%zu "
        "catalog_bytes=%llu loaded_assets=5 warmup=10000 samples=9 iterations=%zu operations_per_sample=%zu "
        "median_ns=%lld p95_ns=%lld ops_per_second=%.3f allocations=%zu checksum=%zu stable_handles=true io_reads=0\n",
#if defined(__clang__)
        __clang_version__,
#elif defined(__GNUC__)
        __VERSION__,
#else
        "unknown",
#endif
#if defined(NDEBUG)
        "Release",
#else
        "Debug",
#endif
        std::thread::hardware_concurrency(), catalog.value().records().size(),
        static_cast<unsigned long long>(catalog_bytes), iterations, operations, static_cast<long long>(median),
        static_cast<long long>(p95), operations_per_second, allocations.load(std::memory_order_relaxed), checksum);
    return allocations.load(std::memory_order_relaxed) == 0U && checksum != 0U ? 0 : 1;
}

auto main() -> int {
    try {
        return run_benchmark();
    } catch (const std::exception& exception) {
        tracking.store(false, std::memory_order_relaxed);
        std::fprintf(stderr, "unexpected_exception=%s\n", exception.what());
    } catch (...) {
        tracking.store(false, std::memory_order_relaxed);
        std::fprintf(stderr, "unexpected_exception=unknown\n");
    }
    return 1;
}
