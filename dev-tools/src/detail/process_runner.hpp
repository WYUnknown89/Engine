#pragma once

#include "arpg/assets/error.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace arpg::tools::detail {

struct ProcessResult {
    int exit_code{-1};
    std::string output{};
};

[[nodiscard]] auto run_process(std::string_view executable,
                               const std::vector<std::string>& arguments) -> assets::AssetResult<ProcessResult>;

} // namespace arpg::tools::detail
