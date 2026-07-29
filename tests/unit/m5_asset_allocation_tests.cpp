#include "arpg/assets/asset_manager.hpp"
#include "arpg/assets/store.hpp"
#include "arpg/tools/asset_compiler.hpp"
#include "m5_asset_fixtures.hpp"

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#include <new>
#include <span>
#include <string_view>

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

class CountingStore final : public arpg::assets::IAssetStore {
  public:
    explicit CountingStore(std::filesystem::path root) : directory_(std::move(root)) {}
    auto read(const std::string_view locator) const -> arpg::assets::AssetResult<std::vector<std::byte>> override {
        reads_.fetch_add(1U, std::memory_order_relaxed);
        return directory_.read(locator);
    }
    void reset() noexcept { reads_.store(0U, std::memory_order_relaxed); }
    [[nodiscard]] auto reads() const noexcept -> std::size_t { return reads_.load(std::memory_order_relaxed); }

  private:
    arpg::assets::DirectoryAssetStore directory_;
    mutable std::atomic_size_t reads_{0U};
};

} // namespace

void* operator new(const std::size_t size) { return allocate(size); }
void* operator new[](const std::size_t size) { return allocate(size); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

auto run_test() -> int {
    arpg::tests::m5::FixtureTree fixture;
    fixture.populate_all_types();
    if (!arpg::tools::cook_assets(fixture.source, fixture.compiled)) {
        return 1;
    }
    auto store = std::make_shared<CountingStore>(fixture.compiled);
    const auto catalog = arpg::assets::read_catalog(*store);
    if (!catalog) {
        return 1;
    }
    arpg::assets::AssetManager manager{catalog.value(), store};
    const auto id = arpg::assets::parse_asset_id("11111111-1111-4111-8111-111111111111").value();
    const auto handle = manager.load<arpg::assets::ShaderAsset>(id);
    if (!handle || manager.get(handle.value()) == nullptr) {
        return 1;
    }
    store->reset();
    allocations.store(0U, std::memory_order_relaxed);
    tracking.store(true, std::memory_order_relaxed);
    std::size_t checksum{};
    for (std::size_t iteration = 0U; iteration < 100'000U; ++iteration) {
        const auto* record = manager.catalog().find(id);
        const auto cached = manager.load<arpg::assets::ShaderAsset>(id);
        const auto* shader = cached ? manager.get(cached.value()) : nullptr;
        if (record != nullptr && shader != nullptr) {
            checksum += shader->spirv.size();
        }
    }
    tracking.store(false, std::memory_order_relaxed);
    const auto allocation_count = allocations.load(std::memory_order_relaxed);
    const auto read_count = store->reads();
    std::printf("m5_asset_allocation_tests operations=300000 allocations=%zu io_reads=%zu checksum=%zu\n",
                allocation_count, read_count, checksum);
    return allocation_count == 0U && read_count == 0U && checksum != 0U ? 0 : 1;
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
