#include "arpg/tools/asset_compiler.hpp"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <string_view>

namespace {

void print_usage() {
    std::fprintf(stderr, "Usage:\n"
                         "  arpg_asset_tool init <source>\n"
                         "  arpg_asset_tool validate <source-root>\n"
                         "  arpg_asset_tool cook <source-root> <compiled-root>\n"
                         "  arpg_asset_tool inspect <compiled-root>\n");
}

} // namespace

auto main(const int argument_count, char** arguments) -> int {
    try {
        if (argument_count < 2) {
            print_usage();
            return 2;
        }
        const std::string_view command{arguments[1]};
        if (command == "init" && argument_count == 3) {
            const auto result = arpg::tools::initialize_asset_metadata(arguments[2]);
            if (!result) {
                std::fprintf(stderr, "init failed: %s\n", result.error().message.c_str());
                return 1;
            }
            return 0;
        }
        if (command == "validate" && argument_count == 3) {
            const auto result = arpg::tools::validate_assets(arguments[2]);
            if (!result) {
                std::fprintf(stderr, "validate failed: %s\n", result.error().message.c_str());
                return 1;
            }
            std::printf("validated discovered=%zu imported=%zu\n", result.value().discovered, result.value().imported);
            return 0;
        }
        if (command == "cook" && argument_count == 4) {
            const auto result = arpg::tools::cook_assets(arguments[2], arguments[3]);
            if (!result) {
                std::fprintf(stderr, "cook failed: %s\n", result.error().message.c_str());
                return 1;
            }
            std::printf("cooked discovered=%zu imported=%zu written=%zu reused=%zu\n", result.value().discovered,
                        result.value().imported, result.value().written, result.value().reused);
            return 0;
        }
        if (command == "inspect" && argument_count == 3) {
            const auto result = arpg::tools::inspect_catalog(arguments[2]);
            if (!result) {
                std::fprintf(stderr, "inspect failed: %s\n", result.error().message.c_str());
                return 1;
            }
            std::fwrite(result.value().data(), 1U, result.value().size(), stdout);
            return 0;
        }
        print_usage();
        return 2;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "asset tool failed: %s\n", error.what());
        return 1;
    }
}
