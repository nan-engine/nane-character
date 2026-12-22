#include "hair_design.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string_view>

namespace nane::hair {
using Json = nlohmann::json;

bool Design::controls(Zone z) const noexcept {
    return std::ranges::any_of(layers,[&](const Layer& l){return l.zone == z;});
}
bool Design::facial_beard() const noexcept {
    return controls(Zone::beard) || controls(Zone::chin) || controls(Zone::sideburns) || controls(Zone::moustache);
}

Layer defaults(Zone z) {
    Layer l;
    l.zone = z;
    l.id = zones.at(Id(z));
    if (z == Zone::scalp) return l;
    l.lift = .55F;
    l.gravity = 0;
    l.flyaways = 0;
    l.length = 10;
    l.stiffness = .92F;
    if (z == Zone::upper || z == Zone::lower) {
        l.length = z == Zone::upper ? 8.25F : 4.1F;
        l.curl = z == Zone::upper ? 3.45F : 1.45F;
        l.lift = .12F;
        l.color = {.105F,.067F,.045F};
    }
    if (z == Zone::brows) l.length = 6.6F;
    if (z == Zone::moustache) l.length = 11.F;
    if (z == Zone::chin) { l.length = 21.F; l.curl = 2.F; }
    if (z == Zone::sideburns) l.length = 8.F;
    return l;
}

Design preset(std::string_view name) {
    if (std::ranges::find(presets,name)==presets.end())
        throw std::runtime_error("Unknown hairstyle preset.");
    Design d;
    for (Id i=0;i<zones.size();++i) d.layers.push_back(defaults(Zone(i)));
    auto& top = d.layers[0];
    auto& moustache = d.layers[4];
    auto& beard = d.layers[5];
    auto& burns = d.layers[6];
    auto& chin = d.layers[7];
    moustache.enabled = beard.enabled = burns.enabled = chin.enabled = false;
    if (name=="side_part") {
        top.form = Form::part;
        top.part = .60F;
        top.sweep = -.85F;
        top.length = 89;
        top.lift = 22;
        top.curl = 4.8F;
        top.clump = .88F;
        top.width = 1.09F;
        d.tressfx_points = 16;
        d.followers = 0;
    } else if (name=="brushed_back") {
        top.length = 118;
        top.lift = 29;
        top.curl = 13.F;
        top.turns = 1.27F;
        top.sweep = -.168F;
        top.width = 1.13F;
        top.clump = .91F;
        top.flyaways = .075F;
        moustache.enabled = beard.enabled = burns.enabled = true;
        beard.length = 11.5F;
        beard.density = 1.42F;
        beard.thickness = 54;
        beard.curl = 1.1F;
        moustache.density = .90F;
        moustache.length = 10.5F;
        moustache.thickness = 57;
        moustache.curl = -.5F;
        burns.density = 1.29F;
        burns.length = 9.5F;
        burns.thickness = 57;
        top.fade = 13;
        top.density = .95F;
        d.tressfx_points = 16;
        d.followers = 0;
        top.tip = {.29F,.20F,.152F};
        top.dye = .31F;
        d.quality = 2;
    } else if (name=="low_pony" || name=="high_pony") {
        top.form = Form::ponytail;
        top.undercut = name=="high_pony";
        top.tie = top.undercut ? .89F : -.41F;
        top.clump = top.undercut ? .65F : .85F;
        top.sweep = top.undercut ? -.22F : 0.F;
        top.lift = top.undercut ? 15.F : 12.F;
        top.length = top.undercut ? 94.F : 131.F;
        top.radius = top.undercut ? 12.5F : 15.F;
        top.stiffness = top.undercut ? .69F : .32F;
        d.tressfx_points=16;
        moustache.enabled = true;
        if (top.undercut) {
            d.quality=2;
            top.fade=43.F;
            beard.enabled = burns.enabled = true;
            beard.length = moustache.length = burns.length = 1.8F;
            beard.density = moustache.density = burns.density = .62F;
        } else {
            moustache.length = 13.F;
            moustache.sweep = .78F;
            moustache.curl = 1.55F;
            moustache.thickness = 61;
            moustache.density = 1.23F;
        }
    } else if (name=="single_braid" || name=="twin_braids") {
        top.form = Form::braid;
        top.woven = name=="twin_braids";
        top.lanes = top.woven ? 2 : 1;
        top.radius = top.woven ? 13.7F : 19.F;
        top.pitch = top.woven ? 98.F : 115.F;
        top.length = top.woven ? 129.F : 159.F;
        top.lift = top.woven?8.5F:12.F;
        top.tie = -.50F;
        top.clump = .83F;
        top.flyaways = .095F;
        top.curl = top.woven ? 3.6F : 6.F;
        top.whorl = .07F;
        top.fade = 10;
        moustache.enabled = chin.enabled = !top.woven;
        moustache.length = 12.2F;
        moustache.sweep = .31F;
        moustache.thickness = 63;
        chin.length = 15.4F;
        chin.density = 1.46F;
        chin.thickness = 61;
    } else if (name=="waves") {
        top.form = Form::loose;
        d.tressfx_points=32;
        d.followers=0;
        top.length = 287;
        top.curl = 24;
        top.turns = 2.34F;
        top.lift = 18;
        top.part = .49F;
        top.clump = .70F;
        top.stiffness = .74F;
        top.color = {.215F,.156F,.12F};
        top.tip = {.54F,.357F,.249F};
        top.dye = .47F;
    } else if (name=="top_knot") {
        top.form = Form::bun;
        top.tie = .48F;
        top.radius = 21;
        top.length = 215;
        top.lift = 11;
    } else if (name=="buzz" || name=="crop") {
        top.form = Form::crop;
        top.lift = name=="buzz"?2.5F:6.F;
        top.length = name=="buzz"?6.F:24.F;
        top.whorl=.88F;
        top.fade=26;
        top.color={.167F,.140F,.128F};
        d.surface_only=name=="buzz";
        d.relief=1.22F;
        if (d.surface_only) d.quality=2;
        if (d.surface_only) d.layers.resize(1);
    } else {
        for (auto& l:d.layers) l.enabled=false;
    }
    // New styles with free ends opt in. Existing recipes without this key
    // keep the saved static result, including when reopened for editing.
    d.tressfx=top.enabled && top.form!=Form::crop && top.form!=Form::bun;
    if (d.tressfx) d.fibers=top.form==Form::ponytail?16:top.form==Form::braid?10:6;
    if (d.tressfx) {
        for (auto& l:d.layers) if (l.enabled && l.zone!=Zone::scalp && l.length>=2.2F)
            l.attached_fibers=l.zone==Zone::beard?4:l.zone==Zone::chin?3:l.zone==Zone::sideburns?3:
                l.zone==Zone::moustache?2:1;
    }
    return d;
}

namespace {
struct Parameter { const char* name; float Layer::*field; float low, high; };
constexpr Parameter parameters[]{
    {"density",&Layer::density,0,2}, {"length_mm",&Layer::length,.1F,800},
    {"thickness_um",&Layer::thickness,15,220}, {"width",&Layer::width,.15F,3},
    {"lift_mm",&Layer::lift,-8,70}, {"sweep",&Layer::sweep,-1,1},
    {"part",&Layer::part,-1,1}, {"curl_mm",&Layer::curl,-50,50},
    {"turns",&Layer::turns,0,10}, {"clump",&Layer::clump,0,1},
    {"flyaways",&Layer::flyaways,0,1}, {"hairline_mm",&Layer::hairline,-20,25},
    {"stiffness",&Layer::stiffness,0,1}, {"gravity",&Layer::gravity,0,3},
    {"tie",&Layer::tie,-1,1}, {"radius_mm",&Layer::radius,2,40},
    {"pitch_mm",&Layer::pitch,18,240}, {"dye",&Layer::dye,0,1},
    {"whorl",&Layer::whorl,-1,1}, {"fade_mm",&Layer::fade,2,60}
};

void require(bool ok,const std::string& message) {
    if (!ok) throw std::runtime_error("Groom: "+message);
}
void keys(const Json& j,std::initializer_list<std::string_view> known,bool layer=false) {
    require(j.is_object(),"expected an object");
    for (const auto& [key,value]:j.items()) {
        if (layer && std::ranges::find(parameters,key,&Parameter::name)!=std::end(parameters)) continue;
        require(std::ranges::find(known,key)!=known.end(),"unknown setting "+key);
    }
}
template<class T>
T number(const Json& j,const char* name,T old,T lo,T hi) {
    if (!j.contains(name)) return old;
    const auto& v=j.at(name);
    require((std::is_integral_v<T>?v.is_number_integer():v.is_number()) && v>=lo && v<=hi,
            std::string(name)+" must be in ["+std::to_string(lo)+", "+std::to_string(hi)+"]");
    return v.get<T>();
}
template<class T>
Id index(const T& names,const std::string& name) {
    const auto it=std::ranges::find(names,name);
    require(it!=names.end(),"unknown name "+name);
    return Id(it-names.begin());
}
Json xyz(V v) { return Json::array({v.x,v.y,v.z}); }
V vector(const Json& j,float low,float high) {
    require(j.is_array() && j.size()==3,"expected a triple");
    V v{};
    for (int k=0;k<3;++k) {
        const auto& a=j.at(k);
        require(a.is_number() && a>=low && a<=high,"component outside range");
        v[k]=a.get<float>();
    }
    return v;
}
std::vector<V> path(const Json& j) {
    std::vector<V> points;
    if (j.contains("path_mm")) {
        const auto& p=j.at("path_mm");
        require(p.is_array() && p.size()<=64 && p.size()!=1,"path_mm needs 2 to 64 points");
        for (const auto& a:p) points.push_back(vector(a,-1000,1000));
    }
    return points;
}
void write_path(Json& j,const std::vector<V>& points) {
    for (auto v:points) j["path_mm"].push_back(xyz(v));
}
}

Json describe(const Design& d) {
    Json doc{{"version",1},{"seed",d.seed},{"quality",d.quality},{"steps",d.steps},
             {"collisions",d.collisions},{"surface_only",d.surface_only},{"relief_mm",d.relief},
             {"tressfx",d.tressfx},{"tressfx_points",d.tressfx_points},{"followers",d.followers},{"wind",d.wind},
             {"fibers",d.fibers},{"fiber_distance_m",d.fiber_distance},
             {"damping",d.damping},{"simulation_distance_m",d.simulation_distance},{"layers",Json::array()}};
    for (const auto& l:d.layers) {
        Json j{{"zone",zones.at(Id(l.zone))},{"id",l.id},{"enabled",l.enabled},{"form",forms.at(Id(l.form))},
               {"color",xyz(l.color)},{"tip",xyz(l.tip)},{"lanes",l.lanes},{"undercut",l.undercut},
               {"woven",l.woven},{"texture_only",l.texture_only},{"min_mm",xyz(l.lower)},{"max_mm",xyz(l.upper)},{"edits",Json::array()}};
        if (l.zone!=Zone::scalp) j["attached_fibers"]=l.attached_fibers;
        for (const auto& p:parameters) j[p.name]=l.*p.field;
        write_path(j,l.path);
        for (const auto& e:l.edits) {
            Json a{{"guide",e.guide},{"center_mm",xyz(e.center)},{"radius_mm",e.radius},
                   {"offset_mm",xyz(e.offset)},{"at",e.at},{"scale",e.scale},{"width",e.width},{"pin",e.pin}};
            write_path(a,e.path);
            j["edits"].push_back(std::move(a));
        }
        doc["layers"].push_back(std::move(j));
    }
    return doc;
}
Design read_design(const Json& doc) {
    keys(doc,{"version","seed","steps","quality","collisions","layers","surface_only","relief_mm",
              "tressfx","tressfx_points","followers","damping","simulation_distance_m","wind","fibers","fiber_distance_m"});
    number(doc,"version",1,1,1);
    Design d;
    d.seed=number(doc,"seed",d.seed,0U,UINT32_MAX);
    d.steps=number(doc,"steps",d.steps,0,120);
    d.quality=number(doc,"quality",d.quality,0,2);
    d.collisions=doc.value("collisions",true);
    d.surface_only=doc.value("surface_only",false);
    d.relief=number(doc,"relief_mm",d.relief,0.F,4.F);
    d.tressfx=doc.value("tressfx",false);
    d.tressfx_points=number(doc,"tressfx_points",0,0,32);
    require(!d.tressfx_points || d.tressfx_points==8 || d.tressfx_points==16 || d.tressfx_points==32,
            "tressfx_points must be 0 (auto), 8, 16 or 32");
    d.followers=number(doc,"followers",d.followers,0,4);
    d.fibers=number(doc,"fibers",0,0,32);
    d.fiber_distance=number(doc,"fiber_distance_m",d.fiber_distance,.25F,20.F);
    d.wind=number(doc,"wind",d.wind,0.F,32.F);
    d.damping=number(doc,"damping",d.damping,0.F,1.F);
    d.simulation_distance=number(doc,"simulation_distance_m",d.simulation_distance,.25F,100.F);
    const auto& layers=doc.at("layers");
    require(layers.is_array() && layers.size()<=20,"expected up to 20 layers");
    int edit_count=0;
    for (const auto& j:layers) {
        keys(j,{"zone","id","enabled","texture_only","form","color","tip","lanes","undercut","woven","min_mm",
                "max_mm","path_mm","edits","attached_fibers"},true);
        auto l=defaults(Zone(index(zones,j.at("zone").get<std::string>())));
        l.id=j.value("id",l.id);
        require(!l.id.empty() && l.id.size()<=48 && l.id.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.")==std::string::npos,
            "invalid layer id");
        require(std::ranges::find(d.layers,l.id,&Layer::id)==d.layers.end(),"duplicate layer id "+l.id);
        l.form=Form(index(forms,j.value("form",std::string(forms[Id(l.form)]))));
        l.enabled=j.value("enabled",true);
        l.texture_only=j.value("texture_only",false);
        l.undercut=j.value("undercut",false);
        l.woven=j.value("woven",false);
        l.lanes=number(j,"lanes",1,1,12);
        l.attached_fibers=number(j,"attached_fibers",0,0,8);
        require(l.zone!=Zone::scalp || l.attached_fibers==0,"attached_fibers is for facial layers");
        if (j.contains("color")) l.color=vector(j["color"],0,1);
        if (j.contains("tip")) l.tip=vector(j["tip"],0,1);
        if (j.contains("min_mm")) l.lower=vector(j["min_mm"],-1000,1000);
        if (j.contains("max_mm")) l.upper=vector(j["max_mm"],-1000,1000);
        for (int k=0;k<3;++k) require(l.lower[k]<l.upper[k],"empty region");
        for (const auto& p:parameters) l.*p.field=number(j,p.name,l.*p.field,p.low,p.high);
        l.path=path(j);
        if (j.contains("edits")) {
            const auto& edits=j.at("edits");
            require(edits.is_array() && edits.size()<=256 && (edit_count+=int(edits.size()))<=512,
                    "too many edits");
            for (const auto& a:edits) {
                keys(a,{"guide","center_mm","radius_mm","offset_mm","at","scale","width","pin","path_mm"});
                Edit e;
                e.guide=number(a,"guide",-1,-1,1000000);
                if (a.contains("center_mm")) e.center=vector(a["center_mm"],-1000,1000);
                if (a.contains("offset_mm")) e.offset=vector(a["offset_mm"],-800,800);
                e.radius=number(a,"radius_mm",20.F,.1F,500.F);
                e.at=number(a,"at",1.F,.01F,1.F);
                e.scale=number(a,"scale",1.F,0.F,4.F);
                e.width=number(a,"width",1.F,.05F,4.F);
                e.pin=a.value("pin",false);
                e.path=path(a);
                l.edits.push_back(std::move(e));
            }
        }
        d.layers.push_back(std::move(l));
    }
    return d;
}

Json schema() {
    Json ranges;
    for (const auto& p:parameters) ranges[p.name]={p.low,p.high};
    ranges["lanes"]={1,12};
    ranges["attached_fibers"]={0,8};
    return {{"zones",zones},{"forms",forms},{"presets",presets},{"ranges",ranges},
            {"defaults",describe(Design{})},
            {"tressfx_points",{0,8,16,32}},
            {"simulation_ranges",{{"steps",{0,120}},{"quality",{0,2}},{"relief_mm",{0,4}},
                {"followers",{0,4}},{"wind",{0,32}},{"damping",{0,1}},{"simulation_distance_m",{.25F,100}},
                {"fibers",{0,32}},{"fiber_distance_m",{.25F,20}}}},
            {"budgets",{{"layers",20},{"points_per_path",64},{"edits_per_layer",256},
                {"edits",512},{"guides",12000},{"particles",180000},{"tressfx_guides",8192}}},
            {"axes","mm from eye midpoint, +X character left, +Y up, +Z front"},
            {"paths","2 to 64 points relative to the root. The first point is subtracted."},
            {"view","focus in world metres, yaw and pitch in degrees. Capture returns a temporary PNG."},
            {"guide_edit",{{"action","edit"},{"layer","scalp"},{"edit",{{"guide",100000},
                {"at",.77F},{"offset_mm",{8,1,3}},{"pin",true}}}}},
            {"brush_edit",{{"action","edit"},{"layer","scalp"},{"edit",{{"center_mm",{0,85,-90}},
                {"radius_mm",35},{"scale",1.2F},{"width",.86F}}}}},
            {"publish","bake installs a preview. Call save_character separately to publish."},
            {"example",describe(preset("twin_braids")).at("layers").at(0)}};
}
} // namespace nane::hair
