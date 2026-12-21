#pragma once

#include <filesystem>
#include <nlohmann/json_fwd.hpp>

namespace nane {

// Keep the scene's model path stable. A Studio revision contains a second,
// editable model, and the runtime model retains the original bone palette.
void publish_imported_model(const std::filesystem::path& assets,
    const std::filesystem::path& document, const nlohmann::json& previous,
    nlohmann::json& next);

} // namespace nane
