#include "tailoring.hpp"
#include "character_wardrobe.hpp"
#include "imported_publication.hpp"
#include "png_encoder.hpp"
#include <nlohmann/json.hpp>
#include <fstream>
#include <stdexcept>

namespace nane::tailoring {
namespace fs=std::filesystem;
using Json=nlohmann::json;
namespace {
Json recipe(const fs::path& model) {
    const auto file=model.parent_path()/"tailoring.json";
    if (!fs::is_regular_file(fs::symlink_status(file))) throw std::runtime_error("Missing tailoring recipe.");
    return read_file(file);
}
} // namespace
Outfit load_gnm_outfit(const fs::path& model,Id bones) {
    const auto meta=read_file(model);
    if (!meta.contains("studio_tailoring")) return {};
    if (meta.at("studio_tailoring")!="tailoring.json") throw std::runtime_error("Invalid tailoring recipe.");
    return read_outfit(recipe(model),bones);
}
Body fitting_body(const fs::path& model,CookedModelAsset& m) {
    // GNM revisions retain the uncut body index stream in the Studio-only
    // recipe. A second fitting, removal and contact tests always see it.
    if (!read_file(model).contains("studio_tailoring")) return mannequin(m);
    auto source=recipe(model);
    if (source.empty() || !source.at(0).contains("body_surface")) return mannequin(m);
    auto& stream=source.at(0).at("body_surface");
    auto part=std::ranges::find_if(m.submeshes,[](const auto& p){return p.name=="surface";});
    if (part==m.submeshes.end() || !stream.is_array() || stream.size()%3 || stream.size()<part->index_count ||
        stream.size()>3000000 || stream.size()+m.indices.size()>UINT32_MAX)
        throw std::runtime_error("Invalid GNM surface in clothing recipe.");
    std::vector<Id> indices;
    indices.reserve(stream.size());
    for (const auto& j:stream) {
        if (!j.is_number_unsigned() || j>=m.vertices.size()) throw std::runtime_error("Bad GNM skin index.");
        indices.push_back(j.get<Id>());
    }
    const auto delta=indices.size()-part->index_count;
    const auto first=m.indices.begin()+part->first_index;
    m.indices.erase(first,first+part->index_count);
    m.indices.insert(m.indices.begin()+part->first_index,indices.begin(),indices.end());
    part->index_count=Id(indices.size());
    for (++part;part!=m.submeshes.end();++part) part->first_index+=Id(delta);
    return mannequin(m);
}
namespace {
void json_file(const fs::path& path,const Json& j) {
    std::ofstream out(path,std::ios::binary);
    out<<j.dump()<<'\n';
    out.close();
    if (!out) throw std::runtime_error("Cannot write GNM garment metadata.");
}
std::string write_material(const fs::path& dir,const BakedPbrTextureSet& maps) {
    Json refs;
    const auto texture=[&](const std::string& usage,const std::vector<std::uint8_t>& rgba) {
        const auto data=encode_png_rgba(rgba,maps.width,maps.height);
        if (!data) throw std::runtime_error(data.error);
        const auto key=maps.slot_name+"_"+usage;
        std::ofstream file(dir/(key+".png"),std::ios::binary);
        file.write(reinterpret_cast<const char*>(data.bytes.data()),std::streamsize(data.bytes.size()));
        file.close();
        if (!file) throw std::runtime_error("Could not write garment texture.");
        const auto name=key+".nanetexture.json";
        json_file(dir/name,{{"schema","nane.asset"},{"version",1},{"kind","texture"},{"name",key},
            {"origin","generated"},{"source",key+".png"},{"source_format","png"},{"usage",usage},
            {"color_space",usage=="base_color"?"srgb":"linear"},{"decode","deferred"},
            {"width",maps.width},{"height",maps.height}});
        refs[usage]=name;
    };
    texture("base_color",maps.base_color_rgba);
    texture("normal",maps.normal_rgba);
    texture("metallic_roughness",maps.metallic_roughness_rgba);
    const auto name=maps.slot_name+".nanematerial.json";
    json_file(dir/name,{{"schema","nane.asset"},{"version",1},{"kind","material"},{"name",maps.slot_name},
        {"double_sided",true},{"occlusion_in_metallic_roughness",true},{"textures",refs},
        {"pbr",{{"base_color",{1,1,1,1}},{"metallic",0},{"roughness",1},{"ambient_occlusion",1},
                {"ior",1.32},{"model","standard"},{"subsurface_profile","none"},{"subsurface_strength",0}}}});
    return name;
}
} // namespace

void include_clip(const fs::path& staged,const AnimationClip& input) {
    if (input.name.empty() || input.tracks.empty() || !(input.duration_seconds>0 && input.duration_seconds<=600.f))
        throw std::runtime_error("Select a body animation before including it.");
    auto doc=read_file(staged);
    auto& clips=doc["animations"];
    if (clips.is_null()) clips=Json::array();
    auto clip=input;
    const bool preview=clip.name.starts_with("Preview / ");
    if (preview) clip.name.erase(0,10);
    if (clip.name.starts_with("Saved / ")) clip.name="Tailor / "+clip.name.substr(8);
    else if ((preview || clip.name.starts_with("Game / ")) && !clip.name.starts_with("Tailor / "))
        clip.name="Tailor / "+clip.name;
    auto it=std::ranges::find_if(clips,[&](const auto& entry) {return entry.value("name","")==clip.name;});
    // Never overwrite an imported animation or one of its dependencies.
    // Only the private uncorrected clip is retained across future fits.
    if (it!=clips.end() && !it->value("tailor_take",false))
        throw std::runtime_error("A clip named '"+clip.name+"' already belongs to this model.");
    if (it==clips.end() && clips.size()>=256) throw std::runtime_error("Too many clips in this character.");
    const auto index=std::size_t(std::distance(clips.begin(),it));
    const auto ref="tailor_take_"+std::to_string(index)+".naneanim";
    const auto file=staged.parent_path()/ref;
    if (fs::exists(file) && (it==clips.end() || it->value("path","")!=ref))
        throw std::runtime_error("The clip output path is already in use.");
    std::string error;
    if (!write_cooked_anim_file(file,clip,error)) throw std::runtime_error(error);
    Json metadata={{"name",clip.name},{"duration_seconds",clip.duration_seconds},{"path",ref},{"tailor_take",true}};
    if (it==clips.end()) clips.push_back(std::move(metadata));
    else *it=std::move(metadata);
    json_file(staged,doc);
}

void retain_clips(const fs::path& source,const fs::path& staged) {
    // A face or body regeneration starts from a new document, while a
    // wardrobe refit already snapshots the original animation files.
    if (!read_file(source).contains("animations")) return;
    auto model=load_cooked_model_asset(source.parent_path(),source.filename());
    if (!model) throw std::runtime_error(model.error().message);
    for (const auto& clip:model->animations) include_clip(staged,clip);
}

ExportOptions export_options(const fs::path& model) {
    const auto j=read_file(model).value("studio_cloth_export",Json::object());
    return {j.value("full_body",false),j.value("pose_clips",false)};
}
void stage_gnm(const fs::path& model,const fs::path& folder,const Outfit& outfit,ExportOptions options) {
    auto doc=read_file(model);
    if (!doc.contains("gnm_body") || !doc.contains("morphs") || doc.value("generate_lods",true))
        throw std::runtime_error("Tailoring requires a Studio GNM Body.");
    auto loaded=load_cooked_model_asset(model.parent_path(),model.filename());
    if (!loaded) throw std::runtime_error(loaded.error().message);
    auto& m=loaded.value();
    if (!m.is_skinned() || m.prebaked_lods || m.submeshes.size()!=doc.at("materials").size())
        throw std::runtime_error("Unexpected GNM Body layout.");
    const float height=fitting_body(model,m).height;
    std::vector<CharacterSubmeshBuild> sections;
    Id end=0;
    for (const auto& part:m.submeshes) {
        if (part.name.starts_with("cloth_")) break;
        if (part.material_index!=sections.size() || part.first_index!=end || part.index_count>UINT32_MAX-end)
            throw std::runtime_error("Expected contiguous GNM sections.");
        sections.push_back({part.name,CharacterPaintTarget::skin,Id(part.first_index),Id(part.index_count),part.material_index});
        end+=Id(part.index_count);
    }
    if (!end || end>m.indices.size() || !fs::create_directory(folder))
        throw std::runtime_error("Cannot prepare GNM clothing revision.");
    // NMR1 references the original vertex prefix. Keep it byte-for-byte
    // and replace only the previous garment tail, even after repeated edits.
    m.indices.resize(end);
    const auto count=*std::max_element(m.indices.begin(),m.indices.end())+1;
    m.vertices.resize(count);
    m.skin_vertices.resize(count);
    snapshot_gnm_base(model,folder,sections.size());
    auto& parts=doc.at("submeshes");
    auto& materials=doc.at("materials");
    while (parts.size()>sections.size()) parts.erase(parts.size()-1);
    while (materials.size()>sections.size()) materials.erase(materials.size()-1);
    Json saved=outfit_json(outfit);
    if (!outfit.empty() && !options.full_body) {
        std::vector<V3> positions;
        positions.reserve(count);
        for (const auto& v:m.vertices) positions.emplace_back(v.position[0],v.position[1],v.position[2]);
        std::vector<std::uint8_t> hidden(count);
        occlude(outfit,height,positions,hidden);
        for (auto& section:sections) if (section.name=="surface") {
            const auto first=section.first_index,stop=first+section.index_count;
            Id dst=first;
            saved.at(0)["body_surface"]=std::vector<Id>(m.indices.begin()+first,m.indices.begin()+stop);
            for (Id i=first;i<stop;i+=3) {
                const Id a=m.indices[i],b=m.indices[i+1],c=m.indices[i+2];
                if (hidden[a] && hidden[b] && hidden[c]) continue;
                m.indices[dst++]=a;m.indices[dst++]=b;m.indices[dst++]=c;
            }
            if (dst==first) throw std::runtime_error("No exposed body left after fitting.");
            m.indices.erase(m.indices.begin()+dst,m.indices.begin()+stop);
            section.index_count=dst-first;
            for (auto& s:sections) if (s.first_index>=stop) s.first_index-=(stop-dst);
            break;
        }
    }
    for (Id i=0;i<sections.size();++i) {
        parts[i]["first_index"]=sections[i].first_index;
        parts[i]["index_count"]=sections[i].index_count;
    }
    for (const auto& g:outfit) {
        const auto item=mesh(g,height);
        const auto label=names.at(g.pattern.slot);
        const auto material=write_material(folder,textures(g,1024));
        const auto index=Id(sections.size()), base=Id(m.vertices.size());
        sections.push_back({label,CharacterPaintTarget::outfit_primary,Id(m.indices.size()),Id(item.indices.size()),index});
        parts.push_back({{"name",label},{"material",material},{"material_index",index},
            {"first_index",m.indices.size()},{"index_count",item.indices.size()}});
        materials.push_back(material);
        for (auto i:item.indices) m.indices.push_back(i+base);
        m.vertices.insert(m.vertices.end(),item.vertices.begin(),item.vertices.end());
        m.skin_vertices.insert(m.skin_vertices.end(),item.skin_vertices.begin(),item.skin_vertices.end());
    }
    std::string error;
    if (!write_cooked_mesh_file(folder/"body.nanemesh",m.vertices,m.indices,sections,error) ||
        !write_cooked_skin_file(folder/"body.naneskin",m.skeleton,m.skin_vertices,error)) throw std::runtime_error(error);
    doc["mesh"]="body.nanemesh";
    doc["skeleton"]="body.naneskin";
    doc["geometry"]["vertex_count"]=m.vertices.size();
    doc["geometry"]["index_count"]=m.indices.size();
    doc.erase("studio_tailoring");
    doc.erase("studio_cloth_export");
    if (!outfit.empty()) {
        doc["studio_tailoring"]="tailoring.json";
        doc["studio_cloth_export"]={{"full_body",options.full_body},{"pose_clips",options.pose_clips}};
        json_file(folder/"tailoring.json",saved);
    }
    json_file(folder/"studio.naneasset.json",doc);
}
} // namespace nane::tailoring
