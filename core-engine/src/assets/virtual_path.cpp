#include "arpg/assets/virtual_path.hpp"

#include <algorithm>
#include <array>
#include <string>

namespace arpg::assets {

auto ascii_case_fold(const std::string_view value) -> std::string {
    std::string folded;
    folded.reserve(value.size());
    for (const auto character : value) {
        if (character >= 'A' && character <= 'Z') {
            folded.push_back(static_cast<char>(character - 'A' + 'a'));
        } else {
            folded.push_back(character);
        }
    }
    return folded;
}

auto VirtualPath::parse(const std::string_view text) -> AssetResult<VirtualPath> {
    if (text.empty() || text.front() == '/' || text.back() == '/' || text.starts_with("//") ||
        (text.size() >= 2U && ((text[0U] >= 'A' && text[0U] <= 'Z') || (text[0U] >= 'a' && text[0U] <= 'z')) &&
         text[1U] == ':')) {
        return AssetResult<VirtualPath>::failure(AssetErrorCode::invalid_path,
                                                 "virtual path must be a non-empty relative path");
    }
    std::size_t segment_start = 0U;
    for (std::size_t index = 0U; index <= text.size(); ++index) {
        if (index < text.size()) {
            const auto byte = static_cast<unsigned char>(text[index]);
            constexpr std::string_view forbidden{"\\:*?\"<>|"};
            if (byte < 0x20U || byte > 0x7EU || forbidden.find(text[index]) != std::string_view::npos) {
                return AssetResult<VirtualPath>::failure(
                    AssetErrorCode::invalid_path,
                    "virtual path must use filesystem-portable printable ASCII and forward slashes");
            }
        }
        if (index == text.size() || text[index] == '/') {
            const auto segment = text.substr(segment_start, index - segment_start);
            const auto folded = ascii_case_fold(segment);
            const auto stem_end = folded.find('.');
            const auto stem = folded.substr(0U, stem_end);
            constexpr std::array reserved_names{
                std::string_view{"con"},  std::string_view{"prn"},  std::string_view{"aux"},  std::string_view{"nul"},
                std::string_view{"com1"}, std::string_view{"com2"}, std::string_view{"com3"}, std::string_view{"com4"},
                std::string_view{"com5"}, std::string_view{"com6"}, std::string_view{"com7"}, std::string_view{"com8"},
                std::string_view{"com9"}, std::string_view{"lpt1"}, std::string_view{"lpt2"}, std::string_view{"lpt3"},
                std::string_view{"lpt4"}, std::string_view{"lpt5"}, std::string_view{"lpt6"}, std::string_view{"lpt7"},
                std::string_view{"lpt8"}, std::string_view{"lpt9"},
            };
            if (segment.empty() || segment == "." || segment == ".." || segment.back() == '.' ||
                segment.back() == ' ' ||
                std::find(reserved_names.begin(), reserved_names.end(), stem) != reserved_names.end()) {
                return AssetResult<VirtualPath>::failure(AssetErrorCode::invalid_path,
                                                         "virtual path contains a non-portable segment");
            }
            segment_start = index + 1U;
        }
    }
    return AssetResult<VirtualPath>::success(VirtualPath{std::string{text}});
}

} // namespace arpg::assets
