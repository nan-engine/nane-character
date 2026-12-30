#include "imported_publication.hpp"

#include "imported_character.hpp"
#include "binary_store.hpp"
#include "dev_character_store.hpp"
#include "scene_uuid.hpp"
#include "hair_bake.hpp"
#include "studio_asset_publication.hpp"
#include "tailoring_export.hpp"

#include <algorithm>
#include <chrono>
#include <format>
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

Path active_revision(const Path& document) {
    const auto key=document.stem().stem();
    const auto base=document.parent_path();
    const auto profile=base/(key.wstring()+L".studio.json");
    if (!fs::exists(profile)) return document;
    if (!contained(base,profile)) throw std::runtime_error("Invalid wardrobe profile.");
    const auto value=read_json(profile).value("active","");
    if (value.empty()) return document;
    const auto rev=base/relative(value);
    if (!contained(base/"_studio_versions"/key,rev) || !contained(base,rev) || !fs::is_regular_file(rev))
        throw std::runtime_error("The linked wardrobe revision is missing.");
    return rev;
}

// A compact change detector for the public JSON. Edited metadata must
// not be silently replaced by an editor still holding an older profile.
std::string model_stamp(const Path& document) {
    const auto canonical=read_json(document).dump();
    std::uint64_t result=14695981039346656037ULL;
    for (const unsigned char c:canonical) {
        result^=c;
        result*=1099511628211ULL;
    }
    return std::to_string(result);
}

std::string published_time() {
    using namespace std::chrono;
    return std::format("{:%FT%TZ}",floor<seconds>(system_clock::now()));
}

void validate(const Path& model) {
    ImportedCharacter checked;
    std::string diagnostic;
    if (!checked.load(model,diagnostic))
        throw std::runtime_error("Game model verification failed: " + diagnostic);
}

// Mirror only the dependencies of this model. A folder may contain the
// whole cast, with shared textures and animations. Never move that folder.
template<class Visit>
void visit_files(const Path& model,Visit visit,std::optional<std::size_t> base_materials = {},
                 bool replace_groom = false) {
    const auto from = model.parent_path();
    const auto meta = read_json(model);
    std::set<Path> files;
    auto copy = [&](const Path& ref) {
        if (!files.insert(ref).second) return;
        if (!contained(from,from/ref) || !fs::is_regular_file(fs::symlink_status(from/ref)))
            throw std::runtime_error("Missing or linked character file: " + generic(ref));
        visit(from/ref,ref);
    };
    if (!base_materials) {
        copy(model.filename());
        if (meta.contains("studio_tailoring")) {
            if (meta.at("studio_tailoring")!="tailoring.json") throw std::runtime_error("Invalid clothing dependency.");
            copy("tailoring.json");
        }
    }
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
        const auto material = read_json(from/name);
        if (!material.contains("textures")) continue;
        for (const auto& tex : material.at("textures")) {
            const auto descriptor = relative(tex.get<std::string>());
            copy(descriptor);
            auto package = descriptor.parent_path();
            if (package.filename() == "textures") package = package.parent_path();
            copy(package/relative(read_json(from/descriptor).at("source").get<std::string>()));
        }
    }
    if (meta.contains("animations"))
        for (const auto& clip : meta.at("animations")) copy(relative(clip.at("path").get<std::string>()));
}

void snapshot(const Path& model,const Path& to,std::optional<std::size_t> base_materials = {},
              bool replace_groom = false) {
    visit_files(model,[&](const Path& file,const Path& ref) {
        fs::create_directories((to/ref).parent_path());
        fs::copy_file(file,to/ref);
    },base_materials,replace_groom);
}

// A worker reads the mesh, material maps and animation files independently.
// A model revision alone cannot detect an in-place texture replacement.
// Only called when loading, comparing, saving or explicitly checking a link.
std::string input_stamp(const Path& model) {
    std::uint64_t hash=14695981039346656037ULL;
    const auto include=[&](const Path& file,const Path& ref) {
        const auto entry=std::format("{}\n{}\n{}\n",generic(ref),fs::file_size(file),
                                     fs::last_write_time(file).time_since_epoch().count());
        for (const unsigned char c:entry) {hash^=c;hash*=1099511628211ULL;}
    };
    visit_files(model,include);
    const auto identity=model.parent_path()/"gnm_identity.json";
    if (model.filename()=="head.naneasset.json" && fs::is_regular_file(fs::symlink_status(identity)))
        include(identity,identity.filename());
    return std::to_string(hash);
}

// Only touch private staging files. The editable rig, face prefix, original
// animations and tailoring recipe stay intact for the next edit or rollback.
void bake_drapes(const Path& stage,const Path& model,Json& doc,std::vector<Path>& entries) {
    if (!doc.contains("studio_tailoring")) return;
    const auto folder=model.parent_path();
    const auto root=stage/folder;
    const auto recipe=tailoring::read_file(root/"tailoring.json");
    if (std::ranges::none_of(recipe,[](const Json& g){return g.contains("drapes");})) return;
    write_json(stage/model,doc); // includes any compacted groom vertex ranges
    std::vector<std::uint8_t> data;
    auto mesh=hair::read_body(stage/model,data);
    const auto clothes=tailoring::read_outfit(recipe,tailoring::Id(mesh.skeleton.bones.size()));
    tailoring::DrapeBake bake;
    bake.prepare(mesh,data,clothes);
    if (bake.empty()) return;
    std::string error;
    const auto dir=Path("_game")/"cloth";
    if (!fs::create_directories(root/dir)) throw std::runtime_error("Cloth output path is occupied.");
    if (!write_cooked_skin_file(root/dir/"body.naneskin",mesh.skeleton,mesh.skin_vertices,error))
        throw std::runtime_error(error);
    std::ofstream morphs(root/dir/"body.nanemorph",std::ios::binary);
    morphs.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()));
    morphs.close();
    if (!morphs) throw std::runtime_error("Cannot save the clothing and face morphs.");
    doc["skeleton"]=generic(dir/"body.naneskin");
    doc["morphs"]=generic(dir/"body.nanemorph");
    auto& animations=doc["animations"];
    if (animations.is_null()) animations=Json::array();
    std::size_t index=0;
    const auto write=[&](AnimationClip& clip,Json& metadata) {
        const auto file=dir/("take_"+std::to_string(index++)+".naneanim");
        bake.drive(clip);
        if (!write_cooked_anim_file(root/file,clip,error)) throw std::runtime_error(error);
        metadata["path"]=generic(file);
    };
    for (auto& metadata:animations) {
        AnimationClip clip;
        if (!load_cooked_anim_file(root/relative(metadata.at("path").get<std::string>()),clip,error))
            throw std::runtime_error(error);
        write(clip,metadata);
    }
    if (doc.value("studio_cloth_export",Json::object()).value("pose_clips",false)) {
        for (auto& clip:bake.tests()) {
            Json metadata{{"name",clip.name},{"duration_seconds",clip.duration_seconds}};
            write(clip,metadata);
            animations.push_back(std::move(metadata));
        }
    }
    if (animations.empty()) doc.erase("animations");
    entries.push_back(folder/dir);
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
    bake_drapes(stage,model,doc,entries);
    doc.erase("studio_cloth_export");
    doc.erase("studio_tailoring");
    doc.erase("studio_transfer");
    doc.erase("studio_groom");
    // In Dev the runtime package owns its own directory. References are
    // already local, so there is no reason to mirror the authoring layout.
    if (folder.empty()) {
        doc.erase("gnm_body");
        doc.erase("gnm_portrait");
        doc.erase("gnm_source");
        if (doc.contains("animations"))
            for (auto& clip : doc.at("animations")) clip.erase("tailor_take");
        return doc;
    }
    auto rebase = [&](Json& ref) { ref = generic(folder/relative(ref.get<std::string>())); };
    for (auto* key : {"mesh","skeleton","morphs"})
        if (doc.contains(key)) rebase(doc.at(key));
    if (doc.contains("animations"))
        for (auto& clip : doc.at("animations")) {
            clip.erase("tailor_take");
            rebase(clip.at("path"));
        }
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

bool wardrobe_source_current(const Path& assets,const Json& link) {
    try {
        const auto model=assets/relative(link.at("source").get<std::string>());
        if (!contained(assets,model) || !fs::is_regular_file(model)) return false;
        const auto active=active_revision(model);
        return active==assets/relative(link.at("revision").get<std::string>()) &&
            model_stamp(active)==link.value("stamp","") &&
            (!link.contains("inputs") || input_stamp(active)==link.value("inputs",""));
    } catch (const std::exception&) {return false;}
}

bool wardrobe_target_current(const Path& assets,const Path& document,const Json& link) {
    try {
        const auto& pending=link.at("pending_target");
        if (pending.at("document")!=model_stamp(document) ||
            pending.at("active")!=generic(active_revision(document).lexically_relative(assets))) return false;
        for (const auto& [name,expected]:pending.at("models").items()) {
            const auto file=assets/relative(name);
            if (!contained(assets,file) || input_stamp(file)!=expected) return false;
        }
        return true;
    } catch (const std::exception&) {return false;}
}

Json wardrobe_transfer_request(const Path& assets,const Path& document,const Path& active,
                               const Path& uncut,const Json& options) {
    if (!contained(assets,document) || !contained(assets,active) || active_revision(document)!=active)
        throw std::runtime_error("Reopen the saved target rig before importing clothing.");
    const auto resolve=[&](const std::string& value) {
        const Path input(std::u8string(value.begin(),value.end()));
        const auto file=(input.is_absolute()?input:assets/relative(value)).lexically_normal();
        if (!contained(assets,file) || !fs::is_regular_file(file) ||
            !generic(file).ends_with(".naneasset.json") ||
            !StudioAssetPublication::valid_relative_path(file.lexically_relative(assets)))
            throw std::runtime_error("Select a saved model in this project's assets folder.");
        return file;
    };
    const auto linked=read_json(active).value("studio_transfer",Json::object());
    const auto source=resolve(options.value("source",linked.value("source","")));
    if (fs::equivalent(source,document) || fs::equivalent(source,active))
        throw std::runtime_error("Select a different character as the wardrobe source.");
    const auto current=active_revision(source);
    const auto local=[&](const Path& file) {return generic(file.lexically_relative(assets));};
    const bool reuse=!options.value("reset",false) && local(source)==linked.value("source","");
    const Json defaults=reuse?linked:Json::object();
    Json link={{"source",local(source)},{"revision",local(current)},{"stamp",model_stamp(current)},
               {"inputs",input_stamp(current)}};
    // Calibration, uncut neck, portrait and game rig can all be different
    // files. Guard every worker input through Save, then drop this manifest.
    auto& pending=link["pending_target"];
    pending={{"document",model_stamp(document)},{"active",local(active)}};
    const auto watch=[&](const Path& file) {
        if (!contained(assets,file) || !fs::is_regular_file(fs::symlink_status(file)))
            throw std::runtime_error("Missing or linked target dependency: "+generic(file));
        const auto key=local(file);
        if (!pending["models"].contains(key)) pending["models"][key]=input_stamp(file);
    };
    watch(active);
    if (read_json(active).value("studio_gnm",false)) {
        watch(active.parent_path()/"game.naneasset.json");
        watch(active.parent_path()/"portrait/head.naneasset.json");
    }
    Json job={{"action","fit_target"},{"target",generic(active)},{"source",generic(current)},
              {"mode",options.value("mode",defaults.value("mode","calibrated"))},
              {"sections",options.value("sections",defaults.value("sections",Json::object()))},
              {"source_materials",options.value("source_materials",defaults.value("source_materials",false))},
              {"keep_weights",options.value("keep_weights",defaults.value("keep_weights",true))},
              {"inspect",options.value("inspect",true)}};
    const auto& poses=options.contains("fold_poses")?options:defaults;
    if (poses.contains("fold_poses")) {
        const auto& samples=poses.at("fold_poses");
        if (!samples.is_array() || samples.size()>8)
            throw std::runtime_error("Choose up to eight poses on the target skeleton.");
        if (!samples.empty()) job["fold_poses"]=samples;
    }
    if (job.at("mode")=="calibrated") {
        const auto ref=options.value("reference",defaults.value("reference",""));
        // The first publication freezes an unversioned target under
        // original_model. Never calibrate the next transfer on its own output.
        const auto frozen=[&](const Path& live,const Path& candidate) {
            if (candidate!=live || active_revision(live)==live) return candidate;
            const auto profile=live.parent_path()/(live.stem().stem().wstring()+L".studio.json");
            const auto data=read_json(profile);
            const auto original=data.value("original_model","");
            if (original.empty() && data.value("publication",Json::object()).contains("store_revision")) return live;
            if (original.empty()) throw std::runtime_error("Missing original bind. Choose a reference revision.");
            return resolve(generic(live.parent_path()/relative(original)));
        };
        const auto baseline=ref.empty()?current:frozen(source,resolve(ref));
        const auto target=defaults.value("calibration","");
        const auto calibration=target.empty()?active:frozen(document,resolve(target));
        if (baseline!=source && !contained(source.parent_path()/"_studio_versions"/source.stem().stem(),baseline))
            throw std::runtime_error("Choose a reference revision of the linked wardrobe.");
        if (calibration!=document && !contained(document.parent_path()/"_studio_versions"/document.stem().stem(),calibration))
            throw std::runtime_error("Invalid target calibration.");
        if (baseline!=current) watch(baseline);
        watch(calibration);
        link["reference"]=local(baseline);
        link["calibration"]=local(calibration);
        job["reference"]=generic(baseline);
        job["calibration"]=generic(calibration);
    }
    if (!uncut.empty()) {
        if (!contained(assets,uncut) || !fs::is_regular_file(uncut))
            throw std::runtime_error("The original bind is missing. Reopen the target.");
        watch(uncut);
        job["uncut"]=generic(uncut);
    }
    job["link"]=std::move(link);
    return job;
}

Json imported_publication_state(const Path& assets,const Path& document,const Json& profile) {
    try {
        if (document.empty() || !contained(assets,document)) return Json::object();
        auto state=profile.value("publication",Json::object());
        const auto active=active_revision(document);
        state["target"]=generic(document);
        state["revision"]=profile.value("active","");
        const auto revision=profile.value("active","");
        const auto expected=revision.empty()?document:document.parent_path()/relative(revision);
        state["status"]=!state.contains("stamp")?"untracked":
            state.at("stamp")==model_stamp(document) && active==expected ?"current":"changed";
        const auto meta=read_json(active);
        if (meta.contains("studio_transfer")) {
            state["link"]=meta.at("studio_transfer");
            state["source_current"]=wardrobe_source_current(assets,state.at("link"));
        }
        return state;
    } catch (const std::exception& e) {
        return {{"target",generic(document)},{"status","unavailable"},{"error",e.what()}};
    }
}

void stage_wardrobe_bind(const Path& intact,const Path& folder,const Json& link) {
    if (intact.filename()!="studio.naneasset.json" || !link.is_object())
        throw std::runtime_error("The original wardrobe bind is missing.");
    snapshot(intact,folder);
    auto meta=read_json(intact);
    meta["studio_transfer"]=link;
    write_json(folder/intact.filename(),meta);
}

void carry_wardrobe_preview(const Path& intact,const Path& next,const Json& link) {
    stage_wardrobe_bind(intact,next.parent_path()/"base",link);
    auto meta=read_json(next);
    meta["studio_transfer"]=link;
    write_json(next,meta);
}

void snapshot_gnm_base(const Path& model, const Path& to,std::size_t materials,bool replace_groom) {
    snapshot(model,to,materials,replace_groom);
}

void publish_imported_model(const Path& assets, const Path& document,
                            const Json& previous, Json& next, DevCharacters* dev) {
    const auto base = document.parent_path();
    const auto key = document.stem().stem();
    const auto versions = Path("_studio_versions")/key;
    const auto profile = Path(key.wstring()+L".studio.json");
    const auto doc = document.lexically_relative(assets);
    StudioAssetPublication publication;
    std::string error;
    const auto seen=previous.value("publication",Json::object());
    if (dev_asset_path(document))
        throw std::runtime_error("Loose Dev V2 publication is disabled. Use new_character or migrate_character_sources.py.");
    if (!contained(assets,document) || !publication.begin(assets,doc,error))
        throw std::runtime_error(error.empty() ? "The model is outside project assets." : error);
    const auto current = fs::exists(base/profile) ? read_json(base/profile) : Json::object();
    if (current.value("active","") != previous.value("active","") ||
        current.value("original_model","") != previous.value("original_model",""))
        throw std::runtime_error("The active revision changed. Reopen the character.");
    const auto stage = publication.staging_root()/doc.parent_path();
    if (current.value("publication",Json::object())!=seen ||
        (seen.contains("stamp") && model_stamp(document)!=seen.at("stamp")))
        throw std::runtime_error("The published model changed outside Studio. Check the target before saving.");
    if (dev && dev->workspace) {
        // The base model is immutable in the archive. Empty active/history
        // entries refer to that base. Keep older frozen originals intact.
        const auto active=next.value("active","");
        const auto target=active.empty()?document:base/relative(active);
        if (target!=document && (!contained(base/versions,target) || !contained(assets,target)))
            throw std::runtime_error("Invalid Studio revision.");
        const auto editable=read_json(target);
        auto model=target;
        if (editable.value("studio_gnm",false)) {
            model=target.parent_path()/"game.naneasset.json";
            const auto game=read_json(model);
            if (game.contains("morphs") || game.at("mesh")!=editable.at("mesh") ||
                game.at("geometry")!=editable.at("geometry") || game.at("materials")!=editable.at("materials") ||
                !fs::is_regular_file(target.parent_path()/"portrait/head.naneasset.json"))
                throw std::runtime_error("Missing portrait or incompatible GNM game rig.");
        }
        StudioAssetPublication runtime;
        if (!runtime.begin(dev->project/"assets",doc,error) || !runtime.binary())
            throw std::runtime_error("Cannot stage a typed Dev V2 character: "+error);
        const auto scratch=publication.staging_root()/"bake";
        snapshot(model,scratch);
        std::vector<Path> ignored;
        auto metadata=runtime_metadata(scratch,model.filename(),ignored);
        write_json(scratch/document.filename(),metadata);
        const auto output=runtime.staging_root()/doc;
        snapshot(scratch/document.filename(),output.parent_path());
        validate(output);
        const BinaryPackageUpdate update{content_name(doc),seen.value("store_revision",""),
                                         format_scene_uuid(generate_scene_uuid())};
        next["publication"]={{"at_utc",published_time()},{"stamp",model_stamp(document)},
                             {"store_revision",update.revision},{"archive_version",1}};
        const bool existed=fs::exists(base/profile);
        try {
            write_json(base/profile,next);
            dev->save(document,&update,runtime.staging_root());
        } catch (...) {
            if (existed) write_json(base/profile,current);
            else fs::remove(base/profile);
            throw;
        }
        return;
    }
    std::vector<Path> entries;
    const auto commit=[&](const Path& model) {
        next["publication"]={{"at_utc",published_time()},{"stamp",model_stamp(model)}};
        write_json(stage/profile,next);
        entries.push_back(profile);
        for (auto& entry : entries) entry = doc.parent_path()/entry;
        if (!publication.commit(entries,error)) throw std::runtime_error(error);
    };
    auto original = previous.value("original_model","");
    if (original.empty()) {
        // Older Studio profiles used an empty gnm_source for the live document.
        // Freeze it before the first replacement, including all material files.
        auto destination = versions/"original";
        for (unsigned i=2; fs::exists(base/destination); ++i)
            destination = versions/("original_"+std::to_string(i));
        original = generic(destination/document.filename());
        snapshot(document,stage/destination);
        const auto pose=Path(key.wstring()+L".nanepose.json");
        if (fs::is_regular_file(fs::symlink_status(base/pose))) fs::copy_file(base/pose,stage/destination/pose);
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
    auto model = stage/document.filename();
    if (active == backup) {
        // Original data files were never overwritten. Restore the exact document.
        const auto src = fs::exists(stage/backup) ? stage/backup : base/backup;
        fs::create_directories(stage);
        fs::copy_file(src,stage/document.filename());
        validate(src);
        model=src;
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
    entries.push_back(document.filename());
    commit(model);
}
} // namespace nane
