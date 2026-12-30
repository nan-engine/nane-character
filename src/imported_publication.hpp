#pragma once

#include <filesystem>
#include <nlohmann/json_fwd.hpp>

namespace nane {
struct DevCharacters;

void snapshot_gnm_base(const std::filesystem::path& model, const std::filesystem::path& to,
                       std::size_t materials, bool replace_groom = false);

// Keep the intact bind across several edits to one unpublished preview.
void stage_wardrobe_bind(const std::filesystem::path& intact,
                         const std::filesystem::path& folder,const nlohmann::json& link);
void carry_wardrobe_preview(const std::filesystem::path& intact,
                            const std::filesystem::path& next,const nlohmann::json& link);

// Target links are project-relative. Only the worker's private directory
// receives a mesh until the caller accepts the preview with Save.
nlohmann::json wardrobe_transfer_request(const std::filesystem::path& assets,
    const std::filesystem::path& document, const std::filesystem::path& active,
    const std::filesystem::path& uncut, const nlohmann::json& options);
nlohmann::json imported_publication_state(const std::filesystem::path& assets,
    const std::filesystem::path& document, const nlohmann::json& profile);
bool wardrobe_target_current(const std::filesystem::path& assets,const std::filesystem::path& document,
                              const nlohmann::json& link);
bool wardrobe_source_current(const std::filesystem::path& assets, const nlohmann::json& link);

// Keep the scene's model path stable. A Studio revision contains a second,
// editable model, and the runtime model retains the original bone palette.
void publish_imported_model(const std::filesystem::path& assets,
    const std::filesystem::path& document, const nlohmann::json& previous,
    nlohmann::json& next, DevCharacters* dev = nullptr);

} // namespace nane
