#pragma once

#include <filesystem>
#include <nlohmann/json_fwd.hpp>

namespace nane {

void snapshot_gnm_base(const std::filesystem::path& model, const std::filesystem::path& to,
                       std::size_t materials, bool replace_groom = false);

// Keep the scene's model path stable. A Studio revision contains a second,
// editable model, and the runtime model retains the original bone palette.
void publish_imported_model(const std::filesystem::path& assets,
    const std::filesystem::path& document, const nlohmann::json& previous,
    nlohmann::json& next);

} // namespace nane
