#include "arpg/core/detail/lifetime_token.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace {

struct RendererOwnerLifetime {
    std::uint64_t token{arpg::core::detail::acquire_lifetime_token()};
};

class RendererOwnerStorage final {
  public:
    RendererOwnerStorage() = default;
    ~RendererOwnerStorage() { reset(); }

    RendererOwnerStorage(const RendererOwnerStorage&) = delete;
    auto operator=(const RendererOwnerStorage&) -> RendererOwnerStorage& = delete;

    [[nodiscard]] auto construct() noexcept -> RendererOwnerLifetime& {
        reset();
        owner_ = std::construct_at(reinterpret_cast<RendererOwnerLifetime*>(storage_.data()));
        return *owner_;
    }

    void reset() noexcept {
        if (owner_ != nullptr) {
            std::destroy_at(owner_);
            owner_ = nullptr;
        }
    }

  private:
    alignas(RendererOwnerLifetime) std::array<std::byte, sizeof(RendererOwnerLifetime)> storage_{};
    RendererOwnerLifetime* owner_{nullptr};
};

} // namespace

TEST_CASE("M5 renderer lifetime identity survives deterministic address reuse", "[unit][m5][renderer]") {
    RendererOwnerStorage storage;
    auto& first = storage.construct();
    const auto* const reused_address = &first;
    const auto stale_token = first.token;

    storage.reset();
    auto& second = storage.construct();
    REQUIRE(&second == reused_address);
    CHECK(stale_token != 0U);
    CHECK(second.token != 0U);
    CHECK(second.token != stale_token);
}
