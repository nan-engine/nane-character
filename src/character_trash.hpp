#pragma once

#include <filesystem>
#include <vector>

namespace nane {

// Paths are relative to the project. Shared game models stay at their original
// location. Their trash entry is an empty directory, never a copy of the asset.
struct CharacterTrashEntry {
    std::filesystem::path document;
    bool hidden{};
    bool operator==(const CharacterTrashEntry&) const = default;
};

[[nodiscard]] bool trashed_package(const std::filesystem::path& project,
                                   const std::filesystem::path& filename);
[[nodiscard]] std::vector<CharacterTrashEntry> read_character_trash(const std::filesystem::path& project);
void change_character_trash(const std::filesystem::path& project, const CharacterTrashEntry&, bool restore);

} // namespace nane
