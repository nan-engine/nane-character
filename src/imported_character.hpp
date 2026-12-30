#pragma once

#include "character_package.hpp"
#include <memory>

namespace nane {
class AssetVfs;

// Keep the editable state separate from the generator. The renderer owns the
// cooked geometry and its NMR1 stream, so only keep inspection data here.
struct ImportedCharacter {
    using Control = CharacterMorphControl;
    std::filesystem::path root;
    // The engine registry holds a weak reference. Preview loads the same
    // model and its dependencies again after the initial rig inspection.
    std::shared_ptr<AssetVfs> asset_mount;
    std::filesystem::path pose_path;
    std::string model;
    std::string name;
    CookedSkeletonAsset skeleton;
    std::vector<AnimationClip> clips;
    std::vector<Control> controls;
    std::vector<CookedModelSubmesh> parts;
    std::vector<std::string> materials;
    std::size_t vertex_count{};
    std::size_t triangle_count{};
    glm::vec3 center{};
    glm::vec3 extent{};

    [[nodiscard]] static bool accepts(const std::filesystem::path& path);
    [[nodiscard]] bool load(const std::filesystem::path& path, std::string& error);
    [[nodiscard]] bool save_pose(std::string& error) const;
    void apply_controls(SkeletonPose& pose) const noexcept;
};

} // namespace nane
