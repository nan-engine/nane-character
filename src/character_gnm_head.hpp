#pragma once

#include "character_package.hpp"

namespace nane {

// The GNM/OpenXR portrait's NMR1 weights address a contiguous prefix of the
// vertex buffer. Bind it after the body optimizer has finalized its order.
struct CharacterHeadBinding {
    std::uint32_t vertex_prefix{};
    std::vector<std::uint8_t> morphs;
    std::vector<AnimationClip> clips;
    std::vector<std::string> materials;
};

[[nodiscard]] bool bind_gnm_head(const CharacterPackage& pkg,
                                 CharacterMeshBuildResult& mesh,
                                 const std::filesystem::path& staging_dir,
                                 CharacterHeadBinding& binding,
                                 CharacterCookReport& report,
                                 std::string& error,
                                 std::span<BakedPbrTextureSet> body_maps = {});
void apply_gnm_expression(const CookedSkeletonAsset& skeleton,
                          const FacialPreviewParams& facial, SkeletonPose& pose) noexcept;

// Edit the synchronized OpenXR channels. Only bind to a specific rig for display or export.
[[nodiscard]] bool read_face_take(const std::filesystem::path& file, AnimationClip& output, std::string& error);
[[nodiscard]] bool bind_face_take(const CookedSkeletonAsset& skeleton, AnimationClip& clip, std::string& error);

} // namespace nane
