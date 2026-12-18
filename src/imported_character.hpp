#pragma once

#include "character_package.hpp"

namespace nane {

// Keep the editable state separate from the generator. The renderer owns the
// cooked geometry and its NMR1 stream, so only keep inspection data here.
struct ImportedCharacter {
    using Control = CharacterMorphControl;
    std::filesystem::path root;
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
