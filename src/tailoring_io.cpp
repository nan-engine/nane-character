#include "tailoring.hpp"
#include "icon_system.hpp"
#include <nlohmann/json.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace nane::tailoring {
namespace {
using Json=nlohmann::json;
void check(bool ok) { if (!ok) throw std::runtime_error("Invalid tailoring data or unsupported version."); }
void array(const Json& j,std::size_t limit) { check(j.is_array() && j.size()<=limit); }
Id id(const Json& value) {
    check(value.is_number_integer() && value>=0 && value<=UINT32_MAX);
    return value.get<Id>();
}
Json vec(V2 v) { return {v.x,v.y}; }
Json vec(V3 v) { return {v.x,v.y,v.z}; }
V2 xy(const Json& j) { array(j,2); return {j.at(0).get<float>(),j.at(1).get<float>()}; }
V3 xyz(const Json& j) { array(j,3); return {j.at(0).get<float>(),j.at(1).get<float>(),j.at(2).get<float>()}; }
Json edge(Edge e) { return {e.panel,e.ring,e.corner}; }
Edge edge(const Json& j) { array(j,3);return {id(j.at(0)),id(j.at(1)),id(j.at(2))}; }
constexpr std::string_view digits="0123456789abcdef";
// Store the exact settled floats without duplicating the cut. Hex float
// bits avoid decimal drift at near-touching layers and bound the file size.
Json drapes_json(const Garment& g) {
    Json result=Json::array();
    for (const auto& d:g.drapes) {
        check(d && d->points.size()==g.sheet.points.size() && d->motion.size()<=max_skeleton_bones);
        std::string data;
        data.reserve(8*(12*d->motion.size()+5*d->points.size()));
        const auto put=[&](float x) {
            const auto bits=std::bit_cast<Id>(x);
            for (int i=28;i>=0;i-=4) data.push_back(digits[(bits>>i)&15]);
        };
        for (const auto& m:d->motion) for (int c=0;c<4;++c) for (int j=0;j<3;++j) put(m[c][j]);
        for (Id i=0;i<d->points.size();++i) if (g.sheet.points[i].weld==i) {
            const auto& p=d->points[i];
            put(p.position.x);put(p.position.y);put(p.position.z);put(p.gauge);put(p.loft);
        }
        result.push_back({{"label",d->label},{"bones",d->motion.size()},{"affine_and_points_f32",std::move(data)}});
        if (d->time_seconds>=0) result.back()["time_seconds"]=d->time_seconds;
        for (const auto& t:d->turns) result.back()["turns"].push_back({t.point,vec(t.outward)});
    }
    return result;
}
void load_drapes(Garment& g,const Json& values,Id bones) {
    array(values,max_drapes);
    Id roots=0;
    for (Id i=0;i<g.sheet.points.size();++i) roots+=g.sheet.points[i].weld==i;
    for (const auto& value:values) {
        auto sample=std::make_shared<DrapeSample>();
        sample->label=value.at("label").get<std::string>();
        check(!sample->label.empty() && sample->label.size()<=512);
        if (value.contains("time_seconds")) {
            sample->time_seconds=value.at("time_seconds").get<float>();
            check(sample->time_seconds>=0 && sample->time_seconds<=600.f);
        }
        if (value.contains("turns")) {
            const auto& turns=value.at("turns");
            array(turns,roots);
            for (const auto& turn:turns) {
                check(turn.is_array() && turn.size()==2);
                const auto point=id(turn.at(0));
                const V3 direction=xyz(turn.at(1));
                check(point<g.sheet.points.size() && g.sheet.points[point].weld==point &&
                      (sample->turns.empty() || sample->turns.back().point<point) &&
                      std::abs(glm::length(direction)-1.f)<1.e-5f);
                sample->turns.push_back({point,direction});
            }
        }
        const auto n=id(value.at("bones"));
        check(n && n<=max_skeleton_bones && n==bones);
        const auto& data=value.at("affine_and_points_f32").get_ref<const std::string&>();
        check(data.size()==8*(12*n+5*roots));
        std::size_t cursor=0;
        const auto get=[&]() {
            Id bits=0;
            for (int i=0;i<8;++i) {
                const auto k=digits.find(data.at(cursor++));
                check(k<16);
                bits=bits*16+Id(k);
            }
            const auto x=std::bit_cast<float>(bits);
            check(std::isfinite(x) && std::abs(x)<100);
            return x;
        };
        sample->motion.resize(n,glm::mat4(1));
        for (auto& m:sample->motion) for (int c=0;c<4;++c) for (int j=0;j<3;++j) m[c][j]=get();
        sample->points.resize(g.sheet.points.size());
        for (Id i=0;i<sample->points.size();++i) {
            const auto root=g.sheet.points[i].weld;
            auto& p=sample->points[i];
            if (i!=root) {p=sample->points[root];continue;}
            p.position={get(),get(),get()};
            p.gauge=get();p.loft=get();
            check(glm::length(p.position)<10 && p.gauge>0 && p.gauge<=.03701f && p.loft>=0 && p.loft<=.08001f);
        }
        g.drapes.push_back(std::move(sample));
    }
}

Json material(const Fabric& f) {
    Json j{{"color",vec(f.color)},{"weave",weaves.at(f.weave)},{"thickness",f.thickness},
           {"stretch",f.stretch},{"bend",f.bend},{"density",f.density},{"repeat",f.repeat},{"roughness",f.roughness}};
    j["recovery"]=f.recovery;
    j["damping"]=f.damping;
    j["weft"]=f.weft;
    j["ease"]=f.ease;
    j["length_ease"]=f.length_ease;
    j["crease"]=f.crease;
    j["lining"]=f.lining;
    j["lining_color"]=vec(f.lining_color);
    j["fill"]=f.fill;
    j["softness"]=f.softness;
    j["quilt"]=f.quilt;
    if (!f.print.empty()) {
        std::string data;
        data.reserve(f.print.size()*2);
        for (auto v:f.print) {data.push_back(digits[v>>4]); data.push_back(digits[v&15]);}
        j["rgb256"]=std::move(data);
    }
    return j;
}
Fabric material(const Json& j) {
    Fabric f;
    f.color=xyz(j.at("color"));
    const auto label=j.at("weave").get<std::string>();
    f.weave=Id(std::ranges::find(weaves,label)-weaves.begin());
    j.at("thickness").get_to(f.thickness);
    j.at("stretch").get_to(f.stretch);
    j.at("bend").get_to(f.bend);
    j.at("density").get_to(f.density);
    j.at("repeat").get_to(f.repeat);
    j.at("roughness").get_to(f.roughness);
    j.at("recovery").get_to(f.recovery);
    j.at("damping").get_to(f.damping);
    f.weft=j.value("weft",-1.f);
    f.ease=j.value("ease",0.f);
    f.length_ease=j.value("length_ease",0.f);
    f.crease=j.value("crease",0.f);
    f.lining=j.value("lining",0.f);
    if (j.contains("lining_color")) f.lining_color=xyz(j.at("lining_color"));
    f.fill=j.value("fill",0.f);
    f.softness=j.value("softness",.72f);
    f.quilt=j.value("quilt",0.f);
    if (j.contains("rgb256")) {
        const auto& data=j.at("rgb256").get_ref<const std::string&>();
        check(data.size()==6*max_tile*max_tile);
        f.print.reserve(data.size()/2);
        for (std::size_t i=0;i<data.size();i+=2) {
            auto a=digits.find(data[i]),b=digits.find(data[i+1]);
            check(a<16 && b<16);
            f.print.push_back(std::uint8_t(a*16+b));
        }
    }
    return f;
}
} // namespace

const Garment* find(const Outfit& o,Id slot) noexcept {
    for (const auto& g:o) if (g.pattern.slot==slot) return &g;
    return nullptr;
}
void replace(Outfit& o,Garment g) {
    for (auto& item:o) if (item.pattern.slot==g.pattern.slot) {item=std::move(g);return;}
    o.push_back(std::move(g));
}
void import_print(Fabric& f,const std::filesystem::path& path) {
    IconRgbaImage source;
    std::string error;
    if (!load_icon_source_image(path,source,error) || !source.valid())
        throw std::runtime_error("Cannot open fabric image. "+error);
    auto tile=resize_rgba_square_icon(source,max_tile);
    if (!tile.valid()) throw std::runtime_error("Could not resize the fabric swatch.");
    std::vector<std::uint8_t> rgb;
    rgb.reserve(max_tile*max_tile*3);
    for (Id i=0;i<max_tile*max_tile;++i) for (Id c=0;c<3;++c)
        rgb.push_back(tile.pixels[i*4+c]);
    f.print=std::move(rgb);
    f.weave=5;
}
Json footwear_json(const Footwear& f) {
    return {{"compact",f.compact},{"cuff",f.cuff},{"welt",f.welt},{"lacing",f.lacing},{"pairs",f.pairs},{"cord",f.cord},{"spread",f.spread},{"reach",f.reach},
            {"eyelet",f.eyelet},{"tie",f.tie},{"lace",vec(f.lace)},{"metal",vec(f.metal)},
            {"tread",f.tread},{"rows",f.rows},{"depth",f.depth},{"gap",f.gap},{"bevel",f.bevel},{"rubber",vec(f.rubber)}};
}
Footwear read_footwear(const Json& j) {
    Footwear f;
    f.compact=j.value("compact",false);
    f.cuff=j.value("cuff",f.cuff);f.welt=j.value("welt",f.welt);
    f.lacing=id(j.at("lacing"));f.pairs=id(j.at("pairs"));f.tread=id(j.at("tread"));f.rows=id(j.at("rows"));
    j.at("cord").get_to(f.cord);j.at("spread").get_to(f.spread);j.at("reach").get_to(f.reach);
    j.at("eyelet").get_to(f.eyelet);j.at("tie").get_to(f.tie);
    j.at("depth").get_to(f.depth);j.at("gap").get_to(f.gap);j.at("bevel").get_to(f.bevel);
    f.lace=xyz(j.at("lace"));f.metal=xyz(j.at("metal"));f.rubber=xyz(j.at("rubber"));
    return f;
}
Json pattern_json(const Pattern& p) {
    Json doc{{"schema","nane.pattern"},{"version",1},{"slot",p.slot},{"height",p.height},{"spacing",p.spacing},
             {"panels",Json::array()},{"seams",Json::array()},{"pins",Json::array()}};
    doc["arm_space"]=p.arm_space;
    if (p.formed) doc["formed"]=true;
    if (p.block==9u || p.block==10u || std::ranges::any_of(p.panels,[](const Panel& q){return q.forepart!=0;}))
        doc["footwear"]=footwear_json(p.footwear);
    if (p.block) {
        doc["block"]=styles.at(*p.block);
        Id i=0;
        for (auto m:measures(*p.block)) doc["dimensions"][m.key]=p.dimensions[i++];
    }
    for (const auto& piece:p.panels) {
        Json rings=Json::array();
        for (auto& ring:piece.rings) {
            Json contour=Json::array();
            for (auto v:ring) contour.push_back(vec(v));
            rings.push_back(std::move(contour));
        }
        doc["panels"].push_back({{"name",piece.name},{"rings",std::move(rings)},{"origin",vec(piece.origin)},
            {"yaw",piece.yaw},{"wrap",piece.wrap},{"hoop",piece.hoop},{"sector",piece.sector},{"gathers",piece.gathers},
            {"binding",piece.binding},{"thread",vec(piece.thread)},{"topstitch",piece.topstitch},
            {"skirt_skin",piece.skirt_skin},
            {"back",piece.back},{"fabric",material(piece.fabric)}});
        auto& item=doc["panels"].back();
        if (piece.hand) item["hand"]=piece.hand;
        if (piece.pressed) item["pressed"]=true;
        if (piece.curved) item["curved"]=true;
        if (piece.fringe>0) item["fringe"]=piece.fringe;
        if (piece.sole) item["sole"]=true;
        if (piece.forepart) item["forepart"]=piece.forepart;
        if (piece.leg) item["leg"]=piece.leg;
        if (piece.arm) item["arm"]=piece.arm;
        if (piece.finish) item["finish"]=piece.finish;
        for (const auto& guide:piece.guides) {
            Json arc=Json::array();
            for (auto v:guide.arc) arc.push_back(vec(v));
            item["guides"].push_back({guide.y,guide.left,guide.right,std::move(arc)});
        }
    }
    for (auto& s:p.seams) doc["seams"].push_back({{"a",edge(s.a)},{"b",edge(s.b)},{"reverse",s.reverse}});
    for (auto& pin:p.pins)
        doc["pins"].push_back({{"panel",pin.panel},{"local",vec(pin.local)},{"target",vec(pin.target)}});
    return doc;
}
Pattern read_pattern(const Json& doc) {
    check(doc.at("schema")=="nane.pattern" && doc.at("version")==1);
    Pattern p;
    p.slot=id(doc.at("slot"));
    if (doc.contains("block")) {
        const auto it=std::ranges::find(styles,doc.at("block").get<std::string>());
        check(it!=styles.end());
        p.block=Id(it-styles.begin());
        Id i=0;
        for (auto m:measures(*p.block)) p.dimensions[i++]=doc.at("dimensions").at(m.key).get<float>();
    }
    p.formed=doc.value("formed",false);
    if (doc.contains("footwear")) p.footwear=read_footwear(doc.at("footwear"));
    p.arm_space=doc.value("arm_space",false);
    doc.at("height").get_to(p.height);
    doc.at("spacing").get_to(p.spacing);
    array(doc.at("panels"),max_panels);
    for (const auto& j:doc.at("panels")) {
        Panel piece;
        j.at("name").get_to(piece.name);
        piece.origin=xyz(j.at("origin"));
        j.at("yaw").get_to(piece.yaw);
        j.at("wrap").get_to(piece.wrap);
        j.at("hoop").get_to(piece.hoop);
        piece.sector=j.value("sector",0.f);
        if (j.contains("gathers")) piece.gathers=id(j.at("gathers"));
        piece.binding=j.value("binding",0.f);
        if (j.contains("thread")) piece.thread=xyz(j.at("thread"));
        piece.topstitch=j.value("topstitch",false);
        piece.skirt_skin=j.value("skirt_skin",piece.sector>0);
        piece.pressed=j.value("pressed",false);
        piece.curved=j.value("curved",false);
        piece.fringe=j.value("fringe",0.f);
        piece.sole=j.value("sole",false);
        piece.forepart=j.value("forepart",0);
        if (j.contains("hand")) {
            const auto& hand=j.at("hand");
            check(hand.is_number_integer() && (hand==1 || hand==-1));
            piece.hand=hand.get<int>();
        }
        if (j.contains("arm")) {
            const auto& arm=j.at("arm");
            check(arm.is_number_integer() && arm>=-1 && arm<=1);
            piece.arm=arm.get<int>();
        }
        if (j.contains("finish")) piece.finish=id(j.at("finish"));
        if (j.contains("leg")) {
            const auto& leg=j.at("leg");
            check(leg.is_number_integer() && leg>=-1 && leg<=1);
            piece.leg=leg.get<int>();
        }
        if (j.contains("guides")) {
            array(j.at("guides"),64);
            for (const auto& row:j.at("guides")) {
                array(row,4);
                Guide guide{row.at(0).get<float>(),row.at(1).get<float>(),row.at(2).get<float>()};
                array(row.at(3),5);
                for (Id i=0;i<5;++i) guide.arc[i]=xyz(row.at(3).at(i));
                piece.guides.push_back(guide);
            }
        }
        j.at("back").get_to(piece.back);
        piece.fabric=material(j.at("fabric"));
        array(j.at("rings"),32);
        for (const auto& r:j.at("rings")) {
            array(r,256);
            auto& loop=piece.rings.emplace_back();
            for (const auto& v:r) loop.push_back(xy(v));
        }
        p.panels.push_back(std::move(piece));
    }
    // Earlier measured cuts stored the same eight quarters per last without semantic tags.
    if (!doc.contains("footwear") && (p.block==9u || p.block==10u) && p.formed && p.panels.size()==16) {
        for (Id i=0;i<16;++i) if ((i&2) && p.panels[i].guides.size()==((i&1)?4u:5u))
            p.panels[i].forepart=(i&4)?1:-1;
        if (p.block==9u) {p.footwear.pairs=5;p.footwear.tread=2;p.footwear.depth=3;p.footwear.cuff=12;}
    }
    array(doc.at("seams"),512);
    for (auto& j:doc.at("seams")) p.seams.push_back({edge(j.at("a")),edge(j.at("b")),j.at("reverse").get<bool>()});
    array(doc.at("pins"),512);
    for (auto& j:doc.at("pins")) p.pins.push_back({id(j.at("panel")),xy(j.at("local")),xyz(j.at("target"))});
    validate(p);
    return p;
}

Json outfit_json(const Outfit& o) {
    Json result=Json::array();
    for (const auto& g:o) {
        Json vertices=Json::array();
        for (Id i=0;i<g.sheet.points.size();++i) {
            const auto& v=g.sheet.points[i];
            const auto& s=g.skin.at(i);
            vertices.push_back({v.panel,v.weld,vec(v.local),vec(g.sheet.positions.at(i)),s.joints,s.weights});
        }
        result.push_back({{"pattern",pattern_json(g.pattern)},{"vertices",std::move(vertices)},{"triangles",g.sheet.faces},
                          {"hand_weights",g.hand_weights}});
        if (!g.sheet.loft.empty()) result.back()["loft"]=g.sheet.loft;
        if (!g.sheet.gauge.empty()) result.back()["gauge"]=g.sheet.gauge;
        if (!g.drapes.empty()) result.back()["drapes"]=drapes_json(g);
    }
    return result;
}
Outfit read_outfit(const Json& doc,Id bones) {
    array(doc,slots.size());
    Outfit o;
    for (const auto& item:doc) {
        Garment g;
        g.hand_weights=item.value("hand_weights",false);
        g.pattern=read_pattern(item.at("pattern"));
        check(!find(o,g.pattern.slot));
        const auto& vertices=item.at("vertices");
        const auto& faces=item.at("triangles");
        array(vertices,max_points);
        array(faces,3*max_points);
        check(!faces.empty() && !vertices.empty());
        for (const auto& row:vertices) {
            array(row,6);
            const auto piece=id(row.at(0)),root=id(row.at(1));
            const auto local=xy(row.at(2));
            const auto pos=xyz(row.at(3));
            check(root<=g.skin.size() && piece<g.pattern.panels.size() &&
                glm::all(glm::lessThanEqual(glm::abs(local),V2(3))) && glm::length(pos)<10);
            CookedSkinVertex skin{};
            float sum=0;
            array(row.at(4),4); array(row.at(5),4);
            for (Id k=0;k<4;++k) {
                const auto joint=id(row.at(4).at(k));
                check(joint<bones);
                skin.joints[k]=std::uint16_t(joint);
                row.at(5).at(k).get_to(skin.weights[k]);
                check(skin.weights[k]>=0);
                sum+=skin.weights[k];
            }
            check(std::abs(sum-1.f)<.001f);
            if (root<g.skin.size()) check(g.sheet.points[root].weld==root && g.skin[root]==skin && g.sheet.positions[root]==pos);
            g.sheet.points.push_back({local,piece,root});
            g.sheet.positions.push_back(pos);
            g.skin.push_back(skin);
        }
        if (item.contains("loft")) {
            const auto& fill=item.at("loft");
            array(fill,vertices.size());
            check(fill.size()==vertices.size());
            for (Id i=0;i<vertices.size();++i) {
                const float depth=fill.at(i).get<float>();
                const auto weld=g.sheet.points[i].weld;
                check(depth>=0 && depth<=.08001f && (weld==i || g.sheet.loft[weld]==depth));
                g.sheet.loft.push_back(depth);
            }
        }
        if (item.contains("gauge")) {
            const auto& thickness=item.at("gauge");
            array(thickness,vertices.size());
            check(thickness.size()==vertices.size());
            for (Id i=0;i<vertices.size();++i) {
                const float value=thickness.at(i).get<float>();
                const auto weld=g.sheet.points[i].weld;
                check(value>0 && value<=.03701f && (weld==i || g.sheet.gauge[weld]==value));
                g.sheet.gauge.push_back(value);
            }
        }
        std::vector<bool> used(vertices.size());
        for (const auto& face:faces) {
            array(face,3);
            Triangle t{id(face.at(0)),id(face.at(1)),id(face.at(2))};
            for (Id k=0;k<3;++k) {
                const auto& a=g.sheet.points.at(t[k]);
                const auto& b=g.sheet.points.at(t[(k+1)%3]);
                check(a.panel==b.panel && a.weld!=b.weld && glm::length(a.local-b.local)>.000001f);
                used[t[k]]=true;
            }
            g.sheet.faces.push_back(t);
        }
        check(std::ranges::find(used,false)==used.end());
        if (item.contains("drapes")) load_drapes(g,item.at("drapes"),bones);
        o.push_back(std::move(g));
    }
    return o;
}
Json read_file(const std::filesystem::path& file) {
    // Measure the open file so a path replacement cannot change the size check.
    std::ifstream stream(file,std::ios::binary|std::ios::ate);
    const auto bytes=stream.tellg();
    if (!stream || bytes<0 || bytes>64*1024*1024 || !stream.seekg(0))
        throw std::runtime_error("Cannot read file or file exceeds 64 MiB.");
    return Json::parse(stream);
}
} // namespace nane::tailoring
