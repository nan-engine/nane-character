#include "imported_publication.hpp"

#include "imported_character.hpp"
#include "hair_bake.hpp"
#include "studio_asset_publication.hpp"

#include <fstream>
#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>
#include <vector>

namespace nane {
namespace {
namespace fs = std::filesystem;
using Path = fs::path;
using Json = nlohmann::json;

std::string generic(const Path& p) {
    const auto text = p.generic_u8string();
    return {text.begin(),text.end()};
}

Path relative(const std::string& text) {
    const Path name(std::u8string(text.begin(),text.end()));
    if (!StudioAssetPublication::valid_relative_path(name))
        throw std::runtime_error("Invalid local model reference: " + text);
    return name.lexically_normal();
}

Json read_json(const Path& file) {
    std::ifstream in(file,std::ios::binary);
    if (!in || fs::file_size(file) > 4*1024*1024)
        throw std::runtime_error("Cannot read " + generic(file));
    return Json::parse(in);
}

void write_json(const Path& file, const Json& data) {
    fs::create_directories(file.parent_path());
    std::ofstream out(file,std::ios::binary);
    out << data.dump(2) << '\n';
    out.close();
    if (!out) throw std::runtime_error("Cannot stage " + generic(file));
}

bool contained(const Path& folder, const Path& file) {
    const auto local = fs::weakly_canonical(file).lexically_relative(fs::weakly_canonical(folder));
    return StudioAssetPublication::valid_relative_path(local);
}

void validate(const Path& model) {
    ImportedCharacter checked;
    std::string diagnostic;
    if (!checked.load(model,diagnostic))
        throw std::runtime_error("Game model verification failed: " + diagnostic);
}

// Mirror only the dependencies of this model. A folder may contain the
// whole cast, with shared textures and animations. Never move that folder.
void snapshot(const Path& model,const Path& to,std::optional<std::size_t> base_materials = {},
              bool replace_groom = false) {
    const auto from = model.parent_path();
    const auto meta = read_json(model);
    std::set<Path> files;
    auto copy = [&](const Path& ref) {
        if (!files.insert(ref).second) return;
        if (!contained(from,from/ref) || !fs::is_regular_file(fs::symlink_status(from/ref)))
            throw std::runtime_error("Missing or linked character file: " + generic(ref));
        fs::create_directories((to/ref).parent_path());
        fs::copy_file(from/ref,to/ref);
    };
    if (!base_materials) copy(model.filename());
    if (meta.contains("studio_groom") && meta.at("studio_groom").value("skin_base",false))
        copy("groom_source_skin.png");
    if (meta.contains("studio_groom") && meta.at("studio_groom").value("roughness_base",false))
        copy("groom_source_roughness.png");
    for (const auto* key : {"mesh","skeleton","morphs"}) {
        if (base_materials && std::string_view(key)!="morphs") continue;
        if (meta.contains(key)) copy(relative(meta.at(key).get<std::string>()));
    }
    std::size_t i=0;
    for (const auto& mat : meta.at("materials")) {
        if (base_materials && i++>=*base_materials) break;
        const auto name = relative(mat.get<std::string>());
        if (replace_groom && (name=="groom.nanematerial.json" || name=="groom_roots.nanematerial.json"))
            continue;
        copy(name);
        const auto material = read_json(to/name);
        if (!material.contains("textures")) continue;
        for (const auto& tex : material.at("textures")) {
            const auto descriptor = relative(tex.get<std::string>());
            copy(descriptor);
            auto package = descriptor.parent_path();
            if (package.filename() == "textures") package = package.parent_path();
            copy(package/relative(read_json(to/descriptor).at("source").get<std::string>()));
        }
    }
    if (meta.contains("animations"))
        for (const auto& clip : meta.at("animations")) copy(relative(clip.at("path").get<std::string>()));
}

// Nane resolves mesh, rig, materials, texture descriptors and clips relative
// to the model document. Pixel files stay relative to the texture package.
// Keep Studio's local materials intact for the next edit and for Undo.
Json runtime_metadata(const Path& stage, const Path& model, std::vector<Path>& entries) {
    const auto folder = model.parent_path();
    auto doc = read_json(stage/model);
    hair::compact_body(stage/model,doc);
    if (doc.contains("studio_groom") && doc.at("mesh")=="_game/body.nanemesh") {
        entries.push_back(folder/"_game/body.nanemesh");
        entries.push_back(folder/"_game/body.naneskin");
    }
    doc.erase("studio_tailoring");
    doc.erase("studio_groom");
    auto rebase = [&](Json& ref) { ref = generic(folder/relative(ref.get<std::string>())); };
    for (auto* key : {"mesh","skeleton","morphs"})
        if (doc.contains(key)) rebase(doc.at(key));
    if (doc.contains("animations"))
        for (auto& clip : doc.at("animations")) rebase(clip.at("path"));
    auto& materials = doc.at("materials");
    for (auto& ref : materials) {
        const auto name = relative(ref.get<std::string>());
        auto mat = read_json(stage/folder/name);
        if (mat.contains("textures"))
            for (auto& tex : mat.at("textures")) rebase(tex);
        const auto out = folder/"_game"/name;
        write_json(stage/out,mat);
        entries.push_back(out);
        ref = generic(out);
    }
    for (auto& section : doc.at("submeshes"))
        section["material"] = materials.at(section.at("material_index").get<std::size_t>());
    return doc;
}
} // namespace

void snapshot_gnm_base(const Path& model, const Path& to,std::size_t materials,bool replace_groom) {
    snapshot(model,to,materials,replace_groom);
}

void publish_imported_model(const Path& assets, const Path& document,
                            const Json& previous, Json& next) {
    const auto base = document.parent_path();
    const auto key = document.stem().stem();
    const auto versions = Path("_studio_versions")/key;
    const auto profile = Path(key.wstring()+L".studio.json");
    const auto doc = document.lexically_relative(assets);
    StudioAssetPublication publication;
    std::string error;
    if (!contained(assets,document) || !publication.begin(assets,doc,error))
        throw std::runtime_error(error.empty() ? "The model is outside project assets." : error);
    const auto current = fs::exists(base/profile) ? read_json(base/profile) : Json::object();
    if (current.value("active","") != previous.value("active","") ||
        current.value("original_model","") != previous.value("original_model",""))
        throw std::runtime_error("The active revision changed. Reopen the character.");
    const auto stage = publication.staging_root()/doc.parent_path();
    std::vector<Path> entries;
    auto original = previous.value("original_model","");
    if (original.empty()) {
        // Older Studio profiles used an empty gnm_source for the live document.
        // Freeze it before the first replacement, including all material files.
        auto destination = versions/"original";
        for (unsigned i=2; fs::exists(base/destination); ++i)
            destination = versions/("original_"+std::to_string(i));
        original = generic(destination/document.filename());
        snapshot(document,stage/destination);
        validate(stage/relative(original));
        entries.push_back(destination);
    }
    next["original_model"] = original;
    if (next.contains("history"))
        for (auto& item : next.at("history")) if (item=="") item = original;
    if (next.value("active","").empty()) next["active"] = original;
    const auto active = relative(next.at("active").get<std::string>());
    const auto backup = relative(original);
    for (const auto& name : {active,backup})
        if (!contained(base/versions,base/name) || !contained(assets,base/name))
            throw std::runtime_error("Invalid character revision.");
    if (active == backup) {
        // Original data files were never overwritten. Restore the exact document.
        const auto src = fs::exists(stage/backup) ? stage/backup : base/backup;
        fs::create_directories(stage);
        fs::copy_file(src,stage/document.filename());
        validate(src);
    } else {
        const auto editable = read_json(base/active);
        const bool gnm = editable.value("studio_gnm",false);
        const auto runtime = gnm ? active.parent_path()/"game.naneasset.json" : active;
        snapshot(base/runtime,stage/runtime.parent_path());
        if (gnm) {
            const auto game = read_json(stage/runtime);
            if (game.contains("morphs") || game.at("mesh") != editable.at("mesh") ||
                game.at("geometry") != editable.at("geometry") || game.at("materials") != editable.at("materials"))
                throw std::runtime_error("The game and Studio heads do not match.");
            if (!fs::is_regular_file(base/active.parent_path()/"portrait/head.naneasset.json"))
                throw std::runtime_error("The editable GNM portrait is missing.");
            const auto source = editable.value("gnm_source","");
            const auto body = source.empty() ? backup : relative(source);
            if (!contained(base/versions,base/body) ||
                !(fs::is_regular_file(base/body) || (body == backup && fs::is_regular_file(stage/backup))))
                throw std::runtime_error("The original GNM body is missing.");
            if (source.empty()) {
                auto updated = editable;
                updated["gnm_source"] = original;
                write_json(stage/active,updated);
                entries.push_back(active);
            }
        }
        write_json(stage/document.filename(),runtime_metadata(stage,runtime,entries));
        validate(stage/document.filename());
    }
    write_json(stage/profile,next);
    entries.push_back(document.filename());
    entries.push_back(profile);
    for (auto& entry : entries) entry = doc.parent_path()/entry;
    if (!publication.commit(entries,error)) throw std::runtime_error(error);
}
} // namespace nane
