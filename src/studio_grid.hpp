#pragma once

#include <filesystem>
#include <string>

namespace nane::studio {
inline constexpr const char* stage_asset(bool grid) noexcept {
    return grid ? "studio_stage_10cm.naneasset.json" : "studio_stage_plain.naneasset.json";
}
// The directory belongs to the preview session, never to an editable character.
[[nodiscard]] bool write_stage(const std::filesystem::path& root, std::string& error);
} // namespace nane::studio
