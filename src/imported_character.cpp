#include "imported_character.hpp"
#include "binary_store.hpp"

#include <nlohmann/json.hpp>
#include <glm/common.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>

namespace nane {
namespace {
std::string utf8(const std::filesystem::path& path) {
    const auto u8 = path.generic_u8string();
    return std::string(u8.begin(), u8.end());
}
}

bool ImportedCharacter::accepts(const std::filesystem::path& path) {
    auto filename = utf8(path.filename());
    std::ranges::transform(filename, filename.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return filename.ends_with(".naneasset.json");
}

bool ImportedCharacter::load(const std::filesystem::path& path, std::string& error) {
    *this = ImportedCharacter{};
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(path, ec).lexically_normal();
    if (ec || !accepts(path)) {
        error = "Choose a .naneasset.json character model.";
        return false;
    }
    root = absolute.parent_path();
    for (auto dir = root; dir != dir.root_path(); dir = dir.parent_path()) {
        if (dir.filename() == "assets") {
            root = dir;
            break;
        }
    }
    const auto relative = absolute.lexically_relative(root);
    // Only a real project root can resolve a runtime model. Studio's own
    // extracted sources live on a separate, private filesystem root.
    if (root.filename() == "assets") {
        try {
            asset_mount = binary_view(root);
            if (asset_mount) publish_assets(root, asset_mount);
        } catch (const std::exception& e) {
            error = "Cannot mount " + utf8(root) + ": " + e.what();
            return false;
        }
    }
    std::vector<std::uint8_t> morphs;
    auto loaded = load_model_with_morphs(root, relative, {}, morphs);
    if (!loaded) {
        error = loaded.error().message;
        return false;
    }
    auto& asset = loaded.value();
    if (!asset.is_skinned() || asset.vertices.empty() || asset.skeleton.bones.size() > max_skeleton_bones) {
        error = "Character Studio requires a skinned Nane model.";
        return false;
    }
    model = utf8(relative);
    name = utf8(absolute.stem().stem());
    pose_path = absolute.parent_path() / absolute.stem().stem();
    pose_path += ".nanepose.json";
    vertex_count = asset.vertices.size();
    triangle_count = asset.indices.size() / 3;
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
    for (const auto& v : asset.vertices) {
        const glm::vec3 p(v.position[0], v.position[1], v.position[2]);
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    extent = hi - lo;
    if (!std::isfinite(extent.x) || !std::isfinite(extent.y) || !std::isfinite(extent.z) ||
        extent.y <= 0.F) {
        error = "Invalid character bounds.";
        return false;
    }
    center = lo + .5F * extent;
    skeleton = std::move(asset.skeleton);
    clips = std::move(asset.animations);
    parts = std::move(asset.submeshes);
    for (auto& material : asset.materials) {
        materials.push_back(material.name.empty() ? utf8(material.relative_path.filename()) : material.name);
    }
    if (!morphs.empty()) {
        // The cooked loader validated the NMR1 prefix, range and bone names.
        std::uint32_t count{}, first{};
        if (morphs.size() < 16) { error = "Truncated morph header"; return false; }
        std::memcpy(&count, morphs.data() + 8, sizeof(count));
        std::memcpy(&first, morphs.data() + 12, sizeof(first));
        if (first > skeleton.bones.size() || count > skeleton.bones.size() - first) {
            error = "Morph controls outside skeleton";
            return false;
        }
        for (std::size_t i = first; i < first + count; ++i) {
            auto key = skeleton.bones[i].name.substr(6);
            if (key.empty() || std::ranges::find(controls, key, &Control::name) != controls.end()) {
                error = "Missing or duplicate morph name.";
                return false;
            }
            auto label = key;
            std::ranges::replace(label, '_', ' ');
            if (!label.empty()) label.front() = char(std::toupper(static_cast<unsigned char>(label.front())));
            controls.push_back({i, std::move(key), std::move(label)});
        }
    }
    if (std::filesystem::exists(pose_path, ec)) {
        if (std::filesystem::is_symlink(pose_path, ec) || ec ||
            std::filesystem::file_size(pose_path, ec) > 1024 * 1024 || ec) {
            error = "Cannot safely read .nanepose.json";
            return false;
        }
        std::ifstream file(pose_path, std::ios::binary);
        auto doc = nlohmann::json::parse(file, nullptr, false);
        if (!doc.is_object() || doc["schema"] != "nane.character_pose" || doc["version"] != 1 ||
            doc["model"] != name || !doc["weights"].is_object()) {
            error = "Invalid .nanepose.json for " + name;
            return false;
        }
        for (auto& control : controls) {
            const auto it = doc["weights"].find(control.name);
            if (it == doc["weights"].end()) continue;
            if (!it->is_number() || std::abs(it->get<double>()) > 1.0) {
                error = "Invalid pose weight for " + control.name;
                return false;
            }
            control.value = it->get<float>();
            control.pinned = true;
        }
    }
    return true;
}

void ImportedCharacter::apply_controls(SkeletonPose& pose) const noexcept {
    for (const auto& channel : controls) {
        if (channel.pinned && channel.bone < pose.bone_count)
            pose.local[channel.bone].translation.x = channel.value;
    }
}

} // namespace nane
