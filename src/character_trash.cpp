#include "character_trash.hpp"
#include "imported_character.hpp"
#include "studio_asset_publication.hpp"

#include <algorithm>
#include <stdexcept>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

namespace nane {
namespace {
namespace fs = std::filesystem;
using Path = fs::path;
const Path trash = "characters/.trash";

bool valid(const CharacterTrashEntry& entry) {
    const auto& p = entry.document;
    if (!StudioAssetPublication::valid_relative_path(p) || p != p.lexically_normal()) return false;
    if (p.parent_path() == "characters")
        return !entry.hidden && p.filename().native().ends_with(L".nanechar.json");
    if (*p.begin() != "assets" || !ImportedCharacter::accepts(p)) return false;
    if (std::ranges::find(p, "_studio_versions") != p.end()) return false;
    return entry.hidden || (p.parent_path().parent_path() == "assets/characters" &&
                            p.parent_path().filename() == p.stem().stem());
}

// Check each component before traversing it. A project can contain junctions
// to unrelated asset trees, including under characters or the trash itself.
bool unlinked(Path parent, const Path& relative) {
    for (const auto& component : relative) {
        parent /= component;
        const auto attr = GetFileAttributesW(parent.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) {
            const auto error = GetLastError();
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        }
        if (attr & FILE_ATTRIBUTE_REPARSE_POINT) return false;
    }
    return true;
}
} // namespace

bool trashed_package(const Path& project, const Path& filename) {
    std::error_code ec;
    return fs::is_regular_file(project/trash/"characters"/filename.filename(),ec);
}

std::vector<CharacterTrashEntry> read_character_trash(const Path& project) {
    std::vector<CharacterTrashEntry> entries;
    if (!unlinked(project,trash)) return entries;
    std::error_code ec;
    const auto root = project/trash;
    fs::recursive_directory_iterator it(root,fs::directory_options::skip_permission_denied,ec);
    for (; !ec && it != fs::recursive_directory_iterator{}; it.increment(ec)) {
        const auto attr = GetFileAttributesW(it->path().c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
            it.disable_recursion_pending();
            continue;
        }
        CharacterTrashEntry entry{it->path().lexically_relative(root), (attr & FILE_ATTRIBUTE_DIRECTORY) != 0};
        if (entry.hidden) {
            if (entry.document.extension() != ".removed") continue;
            entry.document.replace_extension();
        }
        if (valid(entry) && (!entry.hidden || fs::is_empty(it->path(),ec))) entries.push_back(entry);
    }
    std::ranges::sort(entries,{},&CharacterTrashEntry::document);
    return entries;
}

void change_character_trash(const Path& project, const CharacterTrashEntry& entry, bool restore) {
    const auto& doc = entry.document;
    auto destination = trash/doc;
    if (entry.hidden) destination += ".removed";
    if (project.empty() || !valid(entry) || !unlinked(project,doc) || !unlinked(project,destination))
        throw std::runtime_error("Choose a saved character inside this project. Linked paths are protected.");
    const auto live = project/doc;
    const auto archived = project/destination;
    if (entry.hidden) {
        const auto archive=Path("art/studio/characters")/(doc.stem().stem().wstring()+L".nanestudio");
        if (!fs::is_regular_file(live) && !(doc.parent_path().parent_path()=="assets/characters" &&
            doc.parent_path().filename()==doc.stem().stem() && unlinked(project,archive) && fs::is_regular_file(project/archive)))
            throw std::runtime_error("The game model is missing.");
        if (restore) {
            if (!fs::is_directory(archived) || !fs::remove(archived))
                throw std::runtime_error("The hidden character entry is missing.");
        } else if (!fs::create_directories(archived)) {
            throw std::runtime_error("This character is already in Trash.");
        }
        return;
    }
    const auto& src = restore ? archived : live;
    const auto& dst = restore ? live : archived;
    if (!fs::is_regular_file(src)) throw std::runtime_error("The character document is missing.");
    if (fs::exists(dst)) throw std::runtime_error("A character already exists at the destination. Nothing was replaced.");
    fs::create_directories(dst.parent_path());
    // No overwrite even if another Studio process saved after the check.
    if (!MoveFileExW(src.c_str(),dst.c_str(),0))
        throw std::system_error(static_cast<int>(GetLastError()),std::system_category(),"Move character");
}
} // namespace nane
