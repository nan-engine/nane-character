#include "hair_bake.hpp"
#include "character_strand_groom.hpp"

#include <glm/geometric.hpp>
#include <glm/gtc/packing.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <map>
#include <stdexcept>
#include <vector>

namespace {
using namespace nane;
using namespace nane::hair;
using Json=nlohmann::json;

void check(bool ok,const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class F>
void rejects(F f,const char* message) {
    try { f(); }
    catch (const std::exception&) { return; }
    throw std::runtime_error(message);
}

void recipes() {
    Design local;
    local.layers.push_back(defaults(Zone::moustache));
    const TemplateBeard mixed(local);
    check(!mixed.covers({0,.016F,0},{},1) && mixed.covers({0,-.012F,0},{},1) &&
          mixed.covers({.055F,.020F,0},{},1),"Moustache edit replaced the entire template beard.");
    for (auto style:presets) {
        const auto doc=describe(preset(style));
        check(describe(read_design(doc))==doc,"Preset did not round trip.");
    }
    auto d=describe(preset("brushed_back"));
    check(read_design(d).tressfx,"Free styles should request TressFX.");
    d.erase("tressfx");
    check(!read_design(d).tressfx,"An old recipe unexpectedly opted in to TressFX.");
    auto invalid=d;
    invalid["layers"].push_back(d["layers"][0]);
    rejects([&]{(void)read_design(invalid);},"Duplicate id accepted.");
    const Json bad{{"version",2},{"quality",3},{"followers",5},{"tressfx_points",12},
                   {"wind",-1},{"seed",1.25},{"bad_key",0},{"fibers",33},{"fiber_distance_m",21}};
    for (const auto& [k,v]:bad.items()) {
        invalid=d;
        invalid[k]=v;
        rejects([&]{(void)read_design(invalid);},"Invalid design setting accepted.");
    }
    invalid=d;
    invalid["layers"][0]["path_mm"]={{1,2,3}};
    rejects([&]{(void)read_design(invalid);},"Single-point path accepted.");
    invalid=d;
    invalid["layers"][0]["edits"]={{{"guide",3},{"at",0}}};
    rejects([&]{(void)read_design(invalid);},"Zero denominator accepted.");
}

void morphs() {
    std::array<Id,4> header{0x31524d4eU,3,2,7};
    std::vector<std::uint8_t> bytes(16+12*6);
    std::memcpy(bytes.data(),header.data(),16);
    for (Id i=0;i<6;i++) {
        const auto value=glm::packHalf1x16(float(i));
        std::memcpy(bytes.data()+16+12*i,&value,2);
    }
    const auto original=bytes;
    Root anchor{{0,1,2},{.25F,.25F,.5F}};
    resize_morphs(bytes,3,std::span(&anchor,1));
    check(bytes.size()==16+12*8,"Wrong morph buffer size.");
    for (Id i=0;i<2;i++) {
        std::uint16_t value{};
        std::memcpy(&value,bytes.data()+16+12*(4*i+3),2);
        check(glm::unpackHalf1x16(value)==float(3*i)+1.25F,"Facial morph interpolation changed.");
    }
    resize_morphs(bytes,3,{});
    check(bytes==original,"Removing groom must restore exact facial morphs.");
    anchor.vertices[1]=3;
    rejects([&]{resize_morphs(bytes,3,std::span(&anchor,1));},"Invalid facial root accepted.");
    bytes[0]=0;
    rejects([&]{resize_morphs(bytes,3,{});},"Invalid morph header accepted.");
}

void solver(const CharacterMeshBuildResult& mesh) {
    auto d=preset("brushed_back");
    d.quality=0;
    d.layers.front().density=2;
    d.layers.back().enabled=true;
    const auto first=simulate(d,mesh);
    const auto second=simulate(d,mesh);
    check(first.guides.size()==second.guides.size() && first.contacts==second.contacts &&
          first.particles==second.particles && first.particles<180000,"Non-repeatable simulation.");
    std::array<Id,zones.size()> counts{};
    for (std::size_t i=0;i<first.guides.size();i++) {
        const auto& g=first.guides[i];
        check(g.points==second.guides[i].points,"Non-repeatable guide.");
        ++counts.at(g.layer);
        for (const auto& v:g.points) check(std::isfinite(glm::length(v)),"Non-finite guide.");
        for (auto k:g.root.vertices) check(k<mesh.vertices.size(),"Bad attachment.");
    }
    for (Id count:counts) check(count>0,"An enabled face or scalp zone is empty.");
    check(first.contacts>0 && !first.base_indices.empty(),"No collision or scalp surface.");
    d.collisions=false;
    d.steps=0;
    const auto rest=simulate(d,mesh);
    check(!rest.contacts && rest.colliders.empty(),"Contacts should be disabled.");
    const auto& head=rest.guides.front();
    check(head.layer==0 && head.points.size()>2,"No editable scalp lock.");
    Edit edit;
    edit.guide=int(head.id);
    edit.offset={3,6,4};
    edit.pin=true;
    edit.width=1.18F;
    d.layers.front().edits.push_back(edit);
    const auto changed=simulate(read_design(describe(d)),mesh);
    const auto& shaped=changed.guides.front();
    check(head.points.front()==shaped.points.front() &&
          glm::distance(shaped.points.back(),head.points.back()+edit.offset)<.001F &&
          shaped.width>head.width,"Pin, offset or width ignored.");
    check(rest.guides[1].points==changed.guides[1].points,"Guide edit changed its neighbours.");
    d.layers[0].edits.front().scale=0;
    check(simulate(d,mesh).guides.size()+1==rest.guides.size(),"Cut guide survived.");
}

void surface(const CharacterMeshBuildResult& mesh) {
    auto d=preset("buzz");
    d.quality=0;
    const auto s=simulate(d,mesh);
    const auto b=bake(d,s,mesh,512);
    check(!b.root_first && !b.moving_count && !b.indices.empty() && b.maps.width==0,
          "Short texture-only cut emitted polygonal strands.");
    check(b.fibers>1000 && b.height.size()==std::size_t(b.scalp.width)*b.scalp.height*4,
          "Root projection missing.");
    float lo=255,hi=0;
    for (std::size_t i=0;i<b.height.size();i+=4) {
        lo=std::min(lo,float(b.height[i]));
        hi=std::max(hi,float(b.height[i]));
    }
    check(hi-lo>20 && b.relief_m>0,"Empty relief.");
    const auto& rgba=b.scalp.base_color_rgba;
    bool cutout=false,opaque=false;
    for (std::size_t i=3;i<rgba.size();i+=4) {
        cutout|=rgba[i]<30;
        opaque|=rgba[i]>200;
    }
    check(cutout && opaque,"No alpha variation on the scalp.");
}

void clipped_beard(const CharacterMeshBuildResult& mesh) {
    auto d=preset("brushed_back");
    d.quality=0;
    for (auto& layer:d.layers) {
        layer.enabled=layer.zone==Zone::beard;
        layer.texture_only=true;
        layer.length=6.8F;
        layer.density=.89F;
    }
    const auto s=simulate(d,mesh);
    const auto a=bake(d,s,mesh,512);
    const auto b=bake(d,s,mesh,512);
    check(!s.guides.empty() && !a.attached_fibers && !a.moving_count &&
          a.beard_mask.size()==512U*256U && a.fibers>s.guides.size(),
          "Clipped surface beard lost its projected fibers.");
    check(a.beard_mask==b.beard_mask && a.height==b.height &&
          a.scalp.base_color_rgba==b.scalp.base_color_rgba,"Unstable beard projection.");
    const auto soft=std::ranges::count_if(a.beard_mask,[](auto v){return v>8 && v<220;});
    check(soft>500 && std::ranges::count(a.beard_mask,0)>soft,
          "Facial coverage must include soft stubble and exposed skin.");
}

void detail(const CharacterMeshBuildResult& mesh) {
    auto d=preset("waves");
    d.quality=0;
    d.fibers=9;
    d.fiber_distance=1.9F;
    d.tressfx_points=8;
    const auto s=simulate(d,mesh);
    auto b=bake(d,s,mesh,640);
    // Only the roughness and occlusion of skin beneath raised roots may
    // change. Keep uncovered texels and the other packed channels exact.
    std::vector<std::uint8_t> skin(384U*384U*4U,160U), orm(skin.size(),180U);
    roots(d,s,mesh,b,skin,384,384,false,orm);
    std::size_t affected=0;
    for (std::size_t i=0;i<orm.size();i+=4) {
        check(orm[i]<=180U && orm[i+1]>=180U && orm[i+2]==180U && orm[i+3]==180U,
              "Root shading changed unrelated skin properties.");
        if (orm[i+1]>180U) ++affected;
    }
    check(affected>0 && affected<orm.size()/4,"Missing localized scalp roughness.");
    Json doc=Json::object();
    runtime_hair(doc,d,b,0);
    const auto& t=doc.at("tressfx");
    check(t.at("version")==3 && t.at("particles")==8 && t.at("fibers")==9 &&
        t.at("fiber_distance")==1.9F && t.at("fiber_radius").get<float>()>0,
        "Missing runtime fiber parameters.");
    d.fibers=0;
    for (auto& l:d.layers) l.attached_fibers=0;
    const auto off=bake(d,s,mesh,640);
    runtime_hair(doc,d,off,0);
    check(b.attached_fibers>0 && !off.attached_fibers && !doc.at("tressfx").contains("fibers") && b.vertices.size()==off.vertices.size() &&
        b.indices==off.indices,"Enabling generated fibers changed the rest topology.");
    d.layers[0].enabled=false;
    d.layers[1].attached_fibers=2;
    const auto face=bake(d,simulate(d,mesh),mesh,640);
    runtime_hair(doc,d,face,187);
    check(!face.moving_count && face.attached.size()==1 && face.attached_fibers==face.attached[0].guides*2 &&
          doc.at("tressfx")["first_vertex"]==0 && doc.at("tressfx")["attached"][0]["first_vertex"]==187,
          "Facial-only detail requires no free guide.");
}

void collar(const CharacterMeshBuildResult& mesh) {
    auto d=preset("twin_braids");
    d.quality=0;
    d.layers[0].length=332;
    const auto s=simulate(d,mesh);
    const auto b=bake(d,s,mesh,640);
    check(b.moving_count==2 && b.moving_points==32 && !b.colliders.empty() &&
        b.colliders.size()<=TressFxStrands::max_contacts,"Long braid contacts or automatic sampling missing.");
    Json doc=Json::object();
    runtime_hair(doc,d,b,37);
    const auto& anchors=doc.at("tressfx").at("contacts");
    for (std::size_t i=0;i<b.colliders.size();++i) {
        const auto& c=b.colliders[i];
        check(c.vertex<mesh.vertices.size() && c.radius>=c.inset && c.inset>0 &&
            anchors.at(i).at("vertex")==c.vertex+(c.vertex<37?0:b.vertices.size()),"Contact not rebased.");
    }
    const int spine=mesh.skeleton.find_bone_index("Spine_03");
    const auto& last=b.skin.at(b.moving_first+(b.moving_points-1)*2);
    float sum=0, support=0;
    for (int i=0;i<4;++i) {
        sum+=last.weights[i];
        if (last.joints[i]==spine) support+=last.weights[i];
    }
    check(std::abs(sum-1)<.0001F && support>.5F,"Hanging braid tips must follow the torso.");
}

void braid(const CharacterMeshBuildResult& mesh) {
    auto d=preset("single_braid");
    d.quality=0;
    d.followers=2;
    const auto s=simulate(d,mesh);
    auto b=bake(d,s,mesh,640);
    check(b.moving_count==1 && b.bindings.size()==1 && b.face.size()>0,"Braid driver or face missing.");
    check(b.vertices.size()==b.skin.size() && b.indices.size()>b.root_first && b.root_first>0,
          "Mismatched bake streams.");
    check(b.moving_first+16U*3<=b.vertices.size() && b.bindings[0].first_vertex>=b.face.size() &&
          std::uint64_t(b.bindings[0].first_vertex)+b.bindings[0].vertex_count<=b.moving_first,
          "The SPOM face insertion shifted the braid out of bounds.");
    Json doc=Json::object();
    runtime_hair(doc,d,b,37);
    const auto& bands=doc.at("tressfx").at("bindings").at(0).at("bands");
    check(doc.at("tressfx").at("version")==3 && bands.size()==3 && bands[1].at("stride")==13 &&
          b.runtime_fibers==b.attached_fibers+19U*b.children_per_guide && b.attached_fibers>0,
          "Generated fibers do not follow all three lobes.");
    d.fibers=0;
    b.children_per_guide=0;
    b.attached.clear();
    b.colliders.clear();
    runtime_hair(doc,d,b,37);
    check(doc.at("tressfx")["first_vertex"]==37U+b.moving_first && doc.at("tressfx")["version"]==2 &&
          doc.at("tressfx")["bindings"][0]["first_vertex"]==37U+b.bindings[0].first_vertex,
          "Incorrect skin offset or TressFX version.");
    d.tressfx=false;
    runtime_hair(doc,d,b,37);
    check(!doc.contains("tressfx"),"Disabled TressFX left stale metadata.");
    CookedModelAsset model;
    model.vertices=std::move(b.vertices);
    model.indices=std::move(b.indices);
    model.submeshes.resize(2);
    auto& strips=model.submeshes[0];
    strips.name="groom";
    strips.index_count=b.root_first;
    auto& scalp=model.submeshes[1];
    scalp.name="groom_roots";
    scalp.first_index=b.root_first;
    scalp.index_count=Id(model.indices.size()-b.root_first);
    author_lods(model,true);
    check(strips.lod_count.front()==b.root_first && strips.lod_count.back()<b.root_first/2,
          "Missing distant hair LOD.");
    const auto boundary=[&](std::size_t level) {
        std::map<std::pair<Id,Id>,int> edges;
        const auto section=std::span(model.indices).subspan(scalp.lod_first[level],scalp.lod_count[level]);
        for (std::size_t i=0;i<section.size();i+=3) for (int j=0;j<3;++j) {
            const auto a=section[i+j],c=section[i+(j+1)%3];
            ++edges[{std::min(a,c),std::max(a,c)}];
        }
        std::erase_if(edges,[](const auto& entry){return entry.second!=1;});
        return edges;
    };
    const auto hairline=boundary(0);
    check(!hairline.empty() && scalp.lod_count.back()<scalp.index_count,"Missing distant surface LOD.");
    for (std::size_t i=0;i<model_lod_count;i++) {
        check(!i || strips.lod_count[i]<=strips.lod_count[i-1],"Increasing hair LOD.");
        check(i>=2 || (scalp.lod_first[i]==b.root_first && scalp.lod_count[i]==scalp.index_count),
              "Portrait surface was decimated.");
        check((!i || scalp.lod_count[i]<=scalp.lod_count[i-1]) && scalp.lod_count[i]%3==0 &&
              std::uint64_t(scalp.lod_first[i])+scalp.lod_count[i]<=model.indices.size(),"Invalid surface LOD.");
        check(boundary(i)==hairline,"Surface was decimated through a hairline.");
        check(std::uint64_t(strips.lod_first[i])+strips.lod_count[i]<=model.indices.size() &&
              strips.lod_count[i]%3==0,"Invalid LOD range.");
    }
    for (auto index:model.indices) check(index<model.vertices.size(),"Invalid hair index.");
    const auto original=model.indices[b.root_first];
    model.indices[b.root_first]=UINT32_MAX;
    rejects([&]{author_lods(model,true);},"Corrupt root indices accepted.");
    model.indices[b.root_first]=original;
    model.indices[0]=UINT32_MAX;
    rejects([&]{author_lods(model,true);},"Corrupt groom topology accepted.");
}
} // namespace

int main() {
    try {
        recipes();
        morphs();
        auto package=nane::make_default_character_package("groom_test");
        package.wardrobe.hair_design=nane::hair::preset("bare");
        const auto mesh=nane::build_character_mesh(package);
        solver(mesh);
        clipped_beard(mesh);
        surface(mesh);
        detail(mesh);
        collar(mesh);
        braid(mesh);
    } catch(const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
    return 0;
}
