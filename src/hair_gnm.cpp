#include "hair_bake.hpp"
#include "imported_publication.hpp"
#include "texture_compression.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace nane::hair {
using Json=nlohmann::json;
using Path=std::filesystem::path;
namespace fs=std::filesystem;
using tailoring::read_file;

namespace {
void write(const Path& path,const Json& j) {
    std::ofstream out(path,std::ios::binary);
    out<<j.dump(2)<<'\n';
    out.close();
    if (!out) throw std::runtime_error("Failed to write groom metadata.");
}
void bytes(const Path& path,std::span<const std::uint8_t> data) {
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()));
    out.close();
    if (!out) throw std::runtime_error("Failed to write groom data.");
}
Id prefix_of(std::span<const std::uint8_t> morphs) {
    if (morphs.size()<16) throw std::runtime_error("Groom needs an NMR1 face.");
    Id n;
    std::memcpy(&n,morphs.data()+4,4);
    return n;
}
void remap_clothing(const Path& model,const Path& folder,Id base,Id old_count,Id count,Id mesh_size) {
    if (read_file(model).at("studio_tailoring")!="tailoring.json" ||
        !fs::is_regular_file(fs::symlink_status(model.parent_path()/"tailoring.json")))
        throw std::runtime_error("Missing clothing recipe.");
    auto clothes=read_file(model.parent_path()/"tailoring.json");
    if (!clothes.empty() && clothes.at(0).contains("body_surface")) {
        auto& ids=clothes.at(0).at("body_surface");
        if (!ids.is_array() || ids.size()>3000000) throw std::runtime_error("Invalid tailored surface.");
        for (auto& id:ids) {
            if (!id.is_number_unsigned() || id<base+old_count || id>=mesh_size)
                throw std::runtime_error("Incompatible clothing surface.");
            id=id.get<Id>()-old_count+count;
        }
    }
    write(folder/"tailoring.json",clothes);
}
} // namespace

static Json write_maps(const Path& folder,const BakedPbrTextureSet& maps,
                       const std::vector<std::uint8_t>& height={}) {
    Json refs;
    const auto texture=[&](const std::string& usage,const auto& data,CookedTextureSemantic semantic) {
        using Format=CookedTexturePixelFormat;
        const bool mono=semantic==CookedTextureSemantic::displacement;
        const bool srgb=semantic==CookedTextureSemantic::base_color;
        CookedTextureAsset pixels;
        pixels.semantic=semantic;
        pixels.color_space=srgb?CookedTextureColorSpace::srgb:CookedTextureColorSpace::linear;
        pixels.width=maps.width;
        pixels.height=maps.height;
        pixels.row_stride_bytes=maps.width*4;
        pixels.pixels=data;
        std::vector<std::uint8_t> packed;
        std::string error;
        Id levels{};
        const float cutoff=srgb?(maps.slot_name=="groom_roots"?.48F:.42F):0;
        if (!cook_texture_to_nanetex(pixels,cutoff,mono?Format::bc4_unorm:Format::bc7_unorm,packed,levels,error))
            throw std::runtime_error(error);
        const auto key=maps.slot_name+"_"+usage;
        bytes(folder/(key+".nanetex"),packed);
        const auto out=key+".nanetexture.json";
        write(folder/out,{{"schema","nane.asset"},{"version",1},{"kind","texture"},{"name",key},
            {"origin","generated"},{"source",key+".nanetex"},{"storage",mono?"bc4":"bc7"},{"usage",usage},
            {"color_space",srgb?"srgb":"linear"},{"mip_levels",levels},{"width",maps.width},{"height",maps.height}});
        refs[usage]=out;
    };
    texture("base_color",maps.base_color_rgba,CookedTextureSemantic::base_color);
    texture("normal",maps.normal_rgba,CookedTextureSemantic::normal);
    texture("metallic_roughness",maps.metallic_roughness_rgba,CookedTextureSemantic::metallic_roughness);
    if (!height.empty()) texture("displacement",height,CookedTextureSemantic::displacement);
    return refs;
}

void runtime_hair(Json& model,const Design& d,const Bake& b,Id base) {
    model.erase("tressfx");
    if (!d.tressfx || (!b.moving_count && b.attached.empty())) return;
    model["tressfx"]={{"version",1},{"first_vertex",b.moving_count?base+b.moving_first:0U},
        {"guides",b.moving_count},{"followers",b.moving_count?d.followers:0},{"damping",d.damping},
        {"stiffness",std::clamp(b.moving_stiffness,0.F,1.F)},{"gravity",std::clamp(b.moving_gravity,0.F,3.F)},
        {"wind",d.wind},{"distance",d.simulation_distance},{"clearance",d.collisions?.00062F:0.F}};
    model["generate_lods"]=false;
    model["skinned_lods"]=false;
    if (!b.bindings.empty()) {
        auto& t=model.at("tressfx");
        t["version"]=2;
        for (const auto& item:b.bindings) {
            t["bindings"].push_back({{"first_vertex",base+item.first_vertex},
                {"vertex_count",item.vertex_count},{"guide",item.guide}});
            if (b.children_per_guide)
                for (const auto& band:item.bands)
                    t["bindings"].back()["bands"].push_back({{"offset",band.offset},
                        {"rows",band.rows},{"stride",band.stride}});
        }
    }
    if (b.moving_points!=8 || b.children_per_guide || !b.attached.empty() || !b.colliders.empty()) {
        model["tressfx"]["version"]=3;
        model["tressfx"]["particles"]=b.moving_count?b.moving_points:8U;
    }
    for (const auto& c:b.colliders) {
        const Id vertex=c.vertex<base?c.vertex:c.vertex+Id(b.vertices.size());
        model["tressfx"]["contacts"].push_back({{"vertex",vertex},{"radius",c.radius},{"inset",c.inset}});
    }
    if (b.children_per_guide || !b.attached.empty()) {
        auto& t=model.at("tressfx");
        t["fibers"]=b.children_per_guide;
        if (b.children_per_guide) t["fiber_radius"]=b.fiber_radius;
        t["fiber_distance"]=d.fiber_distance;
        for (const auto& g:b.attached) {
            t["attached"].push_back({{"first_vertex",base+g.first_vertex},{"particles",g.particles},
                {"guides",g.guides},{"fibers",g.fibers},{"radius",g.radius}});
        }
    }
}

std::string write_scalp(const Path& folder,const Bake& b) {
    const auto name="groom_roots.nanematerial.json";
    Json mat{{"schema","nane.asset"},{"version",1},{"kind","material"},{"name","groom_roots"},
        {"alpha_mode","mask"},{"alpha_cutoff",.48F},
        {"double_sided",false},{"occlusion_in_metallic_roughness",true},
        {"textures",write_maps(folder,b.scalp,b.height)},
        {"pbr",{{"base_color",{1,1,1,1}},{"metallic",0},{"roughness",1},{"ambient_occlusion",1},
                {"ior",1.34F},{"model","standard"},{"subsurface_profile","none"},{"subsurface_strength",0}}}};
    if (b.strand_lighting) {
        mat["pbr"]["model"]="strand_hair";
        mat["pbr"]["metallic"]=1;
    }
    if (b.relief_m>0) mat["spom"]={{"enabled",true},{"displacement_scale",b.relief_m},
                                    {"displacement_center",.5F},{"max_steps",16}};
    write(folder/name,mat);
    return name;
}
std::string write_material(const Path& folder,const BakedPbrTextureSet& maps) {
    const auto refs=write_maps(folder,maps);
    const auto name="groom.nanematerial.json";
    write(folder/name,{{"schema","nane.asset"},{"version",1},{"kind","material"},{"name","groom"},
        {"double_sided",true},{"occlusion_in_metallic_roughness",true},{"textures",refs},
        {"alpha_mode","mask"},{"alpha_cutoff",.42F},{"pbr",{{"base_color",{1,1,1,1}},
        {"metallic",1},{"roughness",1},{"ambient_occlusion",1},{"ior",1.55F},{"model","strand_hair"},
        {"subsurface_profile","none"},{"subsurface_strength",0}}}});
    return name;
}

CharacterMeshBuildResult read_body(const Path& model,std::vector<std::uint8_t>& morphs) {
    auto loaded=load_model_with_morphs(model.parent_path(),model.filename(),{},morphs);
    if (!loaded) throw std::runtime_error(loaded.error().message);
    auto& src=loaded.value();
    if (!src.is_skinned() || src.prebaked_lods || src.submeshes.size()!=src.materials.size() || morphs.empty())
        throw std::runtime_error("Expected a GNM Body with a fixed facial prefix.");
    CharacterMeshBuildResult m;
    m.vertices=std::move(src.vertices);
    m.skin_vertices=std::move(src.skin_vertices);
    m.indices=std::move(src.indices);
    m.skeleton=std::move(src.skeleton);
    Id end=0;
    for (const auto& part:src.submeshes) {
        if (part.material_index!=m.submeshes.size() || part.first_index!=end || part.index_count>UINT32_MAX-end)
            throw std::runtime_error("Expected sequential GNM Body sections.");
        m.submeshes.push_back({part.name,CharacterPaintTarget::skin,end,Id(part.index_count),part.material_index});
        end+=Id(part.index_count);
    }
    return m;
}
std::optional<Design> body_design(const Path& model) {
    const auto doc=read_file(model);
    if (!doc.contains("studio_groom")) return {};
    return read_design(doc.at("studio_groom").at("design"));
}

void compact_body(const Path& model,Json& doc) {
    if (!doc.contains("studio_groom")) return;
    const auto design=read_design(doc.at("studio_groom").at("design"));
    std::vector<std::uint8_t> morphs;
    auto mesh=read_body(model,morphs);
    const auto old=std::ranges::find(mesh.submeshes,"basehair",&CharacterSubmeshBuild::name);
    // A Studio revision retains the imported scalp for Remove and Undo. Strip
    // its draw, unused vertices and material references from the game mesh.
    if (old!=mesh.submeshes.end() && design.controls(Zone::scalp)) {
        const auto slot=old->material_index;
        const auto first=old->first_index,count=old->index_count;
        auto& parts=doc.at("submeshes");
        auto& materials=doc.at("materials");
        if (materials.at(slot)!="portrait_basehair.nanematerial.json" || !count)
            throw std::runtime_error("Unexpected source scalp in the game revision.");
        mesh.indices.erase(mesh.indices.begin()+first,mesh.indices.begin()+first+count);
        mesh.submeshes.erase(old);
        parts.erase(slot);
        materials.erase(slot);
        for (Id i=slot;i<parts.size();++i) {
            auto& part=mesh.submeshes[i];
            part.first_index-=count;
            parts.at(i)["first_index"]=part.first_index;
            parts.at(i)["material_index"]=part.material_index=i;
        }
    }
    const Id prefix=prefix_of(morphs);
    if (prefix>mesh.vertices.size()) throw std::runtime_error("Groom prefix exceeds the game mesh.");
    std::vector<Id> remap(mesh.vertices.size(),UINT32_MAX);
    for (const auto v:mesh.indices) remap.at(v)=0;
    Id next=0;
    for (Id k=0;k<remap.size();++k) {
        if (k>=prefix && remap[k]==UINT32_MAX) continue;
        if (k!=next) {
            mesh.vertices[next]=mesh.vertices[k];
            mesh.skin_vertices[next]=mesh.skin_vertices[k];
        }
        remap[k]=next++;
    }
    for (auto& v:mesh.indices) v=remap[v];
    if (doc.contains("tressfx")) {
        auto& first_vertex=doc.at("tressfx").at("first_vertex");
        auto& t=doc.at("tressfx");
        if (t.at("guides").get<Id>()) first_vertex=remap.at(first_vertex.get<Id>());
        if (t.contains("contacts")) for (auto& item:t.at("contacts")) {
            auto& v=item.at("vertex");
            const Id target=remap.at(v.get<Id>());
            if (target==UINT32_MAX) throw std::runtime_error("Missing skinned contact vertex.");
            v=target;
        }
        const auto rebase=[&](Json& item,std::size_t count) {
            auto& first=item.at("first_vertex");
            const std::size_t a=first.get<Id>();
            // Compaction preserves order. If the two endpoints survived
            // at the original distance, every interior vertex survived too.
            if (!count || a>=remap.size() || count>remap.size()-a ||
                remap[a]==UINT32_MAX || remap[a+count-1]==UINT32_MAX ||
                remap[a+count-1]!=std::size_t{remap[a]}+count-1)
                throw std::runtime_error("A TressFX attachment is not contiguous.");
            first=remap[a];
        };
        if (t.contains("attached")) for (auto& item:t.at("attached")) {
            const std::size_t pairs=item.at("particles").get<Id>();
            const auto guides=item.at("guides").get<Id>();
            if (pairs>32 || guides>12000) throw std::runtime_error("Invalid facial group size.");
            rebase(item,pairs*guides*2U);
        }
        if (t.contains("bindings")) for (auto& item:t.at("bindings"))
            rebase(item,item.at("vertex_count").get<Id>());
    }
    mesh.vertices.resize(next);
    mesh.skin_vertices.resize(next);
    doc["geometry"]["vertex_count"]=next;
    CookedModelAsset geometry;
    geometry.vertices=std::move(mesh.vertices);
    geometry.indices=std::move(mesh.indices);
    for (const auto& p:mesh.submeshes)
        geometry.submeshes.push_back({p.first_index,p.index_count,p.material_index,p.name});
    author_lods(geometry,true);
    doc["geometry"]["index_count"]=geometry.indices.size();
    doc["prebaked_lods"]=true;
    doc["generate_lods"]=false;
    doc["skinned_lods"]=true;
    // Only the publication's private copy is changed here.
    const auto output=model.parent_path()/"_game";
    fs::create_directories(output);
    doc["mesh"]="_game/body.nanemesh";
    doc["skeleton"]="_game/body.naneskin";
    std::string error;
    std::vector<std::uint8_t> binary;
    if (!serialize_prebaked_nanemesh(geometry,binary,error) ||
        !write_cooked_skin_file(output/"body.naneskin",mesh.skeleton,mesh.skin_vertices,error))
        throw std::runtime_error(error);
    bytes(output/"body.nanemesh",binary);
}

BakeStats stage_body(const Path& model,const Path& folder,const std::optional<Design>& design) {
    BakeStats report{};
    auto doc=read_file(model);
    if (!doc.contains("gnm_body") || doc.value("generate_lods",true))
        throw std::runtime_error("Groom requires a Studio GNM Body revision.");
    std::vector<std::uint8_t> morphs;
    auto m=read_body(model,morphs);
    const Id old_size=Id(m.vertices.size());
    auto& parts=doc.at("submeshes");
    auto& materials=doc.at("materials");
    if (!fs::create_directory(folder)) throw std::runtime_error("Cannot stage groom revision.");
    snapshot_gnm_base(model,folder,materials.size(),true);
    // The previous bake may have changed the hairline, brows or beard. Only
    // paint on an unmodified portrait, including after a wardrobe revision.
    const auto clean=folder/"groom_source_skin.png",skin=folder/"portrait_skin.png";
    if (fs::exists(clean)) {
        fs::copy_file(clean,skin,fs::copy_options::overwrite_existing);
        if (!design) fs::remove(clean);
    } else if (design) fs::copy_file(skin,clean);
    const auto response=folder/"groom_source_roughness.png";
    if (fs::exists(response)) {
        fs::copy_file(response,folder/"portrait_skin_metallic_roughness.png",fs::copy_options::overwrite_existing);
        fs::remove(response);
    }
    Id prefix=prefix_of(morphs),old_count=0;
    const auto is_groom=[](const auto& p) { return p.name=="groom" || p.name=="groom_roots"; };
    const auto old=std::ranges::find_if(m.submeshes,is_groom);
    if (old!=m.submeshes.end()) {
        const auto& desc=doc.at("studio_groom");
        if (!desc.at("prefix").is_number_unsigned() || !desc.at("vertices").is_number_unsigned() ||
            desc.at("prefix")>prefix || desc.at("vertices")>old_size) throw std::runtime_error("Invalid groom span.");
        prefix=desc.at("prefix").get<Id>();
        old_count=desc.at("vertices").get<Id>();
        if (old_count>old_size-prefix || prefix+old_count<prefix_of(morphs))
            throw std::runtime_error("Invalid groom prefix.");
        const Id at=old->material_index, first=old->first_index;
        const auto after=std::find_if_not(old,m.submeshes.end(),is_groom);
        const auto stop=after==m.submeshes.end()?m.indices.size():std::size_t{after->first_index};
        if (stop<first || stop>m.indices.size() || stop>UINT32_MAX)
            throw std::runtime_error("Invalid groom index interval.");
        const auto size=static_cast<Id>(stop-first);
        for (std::size_t i=0;i<m.indices.size();++i) {
            auto& v=m.indices[i];
            if ((v>=prefix && v<prefix+old_count)!=(i>=first && i<stop))
                throw std::runtime_error("Groom vertices shared with body.");
            if (v>=prefix+old_count) v-=old_count;
        }
        m.indices.erase(m.indices.begin()+first,m.indices.begin()+stop);
        m.vertices.erase(m.vertices.begin()+prefix,m.vertices.begin()+prefix+old_count);
        m.skin_vertices.erase(m.skin_vertices.begin()+prefix,m.skin_vertices.begin()+prefix+old_count);
        for (auto i=old;i!=after;++i) {parts.erase(at);materials.erase(at);}
        m.submeshes.erase(old,after);
        for (std::size_t i=at;i<m.submeshes.size();++i) m.submeshes[i].first_index-=size;
        resize_morphs(morphs,prefix,{});
    }
    doc.erase("studio_groom");
    doc.erase("tressfx");
    Id added=0;
    if (design) {
        const auto s=simulate(*design,m);
        auto b=bake(*design,s,m);
        report=stats(b,*design,s);
        runtime_hair(doc,*design,b,prefix);
        added=Id(b.vertices.size());
        shade_portrait(*design,s,m,b,folder,true);
        doc["studio_groom"]={{"design",describe(*design)},{"prefix",prefix},{"vertices",added},{"skin_base",true}};
        if (fs::exists(response)) doc["studio_groom"]["roughness_base"]=true;
        if (!b.indices.empty()) {
            const auto cloth=std::ranges::find_if(m.submeshes,[](const auto& p){return p.name.starts_with("cloth_");});
            const auto at=std::size_t(cloth-m.submeshes.begin()),end=m.submeshes.size();
            insert(m,b,morphs);
            const auto first=m.submeshes[at].first_index;
            std::rotate(m.indices.begin()+first,m.indices.begin()+m.submeshes[end].first_index,m.indices.end());
            std::rotate(m.submeshes.begin()+at,m.submeshes.begin()+end,m.submeshes.end());
            for (std::size_t i=at;i<at+m.submeshes.size()-end;++i) {
                const auto& sub=m.submeshes[i];
                const auto mat=sub.name=="groom"?write_material(folder,b.maps):write_scalp(folder,b);
                parts.insert(parts.begin()+i,Json{{"name",sub.name},{"material",mat},{"index_count",sub.index_count}});
                materials.insert(materials.begin()+i,Json(mat));
            }
        }
    }
    Id end=0;
    for (Id i=0;i<m.submeshes.size();++i) {
        auto& part=m.submeshes[i];
        parts.at(i)["first_index"]=part.first_index=end;
        parts.at(i)["material_index"]=part.material_index=i;
        end+=part.index_count;
        if (part.name=="basehair") {
            // Preserve the source texture and its UV correspondence for identity edits.
            const auto key=materials.at(i).get<std::string>();
            if (key!="portrait_basehair.nanematerial.json")
                throw std::runtime_error("Unsupported GNM scalp material.");
            auto mat=read_file(folder/key);
            mat.at("pbr").at("base_color").at(3)=design && design->controls(Zone::scalp)?0:1;
            write(folder/key,mat);
        }
    }
    if (doc.contains("studio_tailoring")) remap_clothing(model,folder,prefix,old_count,added,old_size);
    std::string error;
    if (!write_cooked_mesh_file(folder/"body.nanemesh",m.vertices,m.indices,m.submeshes,error) ||
        !write_cooked_skin_file(folder/"body.naneskin",m.skeleton,m.skin_vertices,error))
        throw std::runtime_error(error);
    bytes(folder/"body.nanemorph",morphs);
    doc["mesh"]="body.nanemesh";
    doc["skeleton"]="body.naneskin";
    doc["morphs"]="body.nanemorph";
    doc["geometry"]["vertex_count"]=m.vertices.size();
    doc["geometry"]["index_count"]=m.indices.size();
    write(folder/"studio.naneasset.json",doc);
    return report;
}
} // namespace nane::hair
