#include "character_wardrobe.hpp"
#include "tailoring_export.hpp"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace nane;
using namespace nane::tailoring;
namespace nane { void check_tailoring_editor(); }
namespace {
void require(bool ok,const char* message) {
    if (!ok) throw std::runtime_error(message);
}
template<class F> void invalid(F operation) {
    try {operation();} catch (const std::exception&) {return;}
    throw std::runtime_error("Invalid tailoring input was accepted.");
}
float area(const Sheet& sheet) {
    float total=0;
    for (auto t:sheet.faces) {
        const auto a=sheet.points[t[0]].local;
        const auto b=sheet.points[t[1]].local-a,c=sheet.points[t[2]].local-a;
        total+=.5f*std::abs(b.x*c.y-b.y*c.x);
    }
    return total;
}
void strict_crossings() {
    // Two nearly coplanar triangles, sharing a complete edge after baking.
    const V3 a(.192864537f,.98063457f,.195063233f),b(.198462486f,.977750838f,.186128795f);
    const V3 c(.18967852f,.982917309f,.199623913f),d(.195142224f,.980558574f,.189837247f);
    const Surface first{a,c,b},second{b,c,d};
    require(!crosses_face(first,second) && !crosses_face(second,first),"Mistook a shared edge for a crossing");
    const Surface planar{V3(0),V3(1,0,0),V3(0,1,0)};
    const Surface contact{V3(0),V3(.3f,.3f,-.01f),V3(.3f,.3f,.01f)};
    require(crosses_face(contact,planar),"Lost a crossing across from a common corner");
}
void cutting(const Body& b) {
    Pattern p=draft(b,5);
    p.panels[0].rings={{{-.2f,0},{.2f,0},{.2f,-.4f},{-.2f,-.4f}}};
    p.panels[0].rings.push_back({{-.05f,-.13f},{.05f,-.13f},{.05f,-.23f},{-.05f,-.23f}});
    require(std::abs(area(cut(p))-.15f)<1.e-5f,"Hole was filled");
    slash(p,{0,0,2},{.1f,-.4f},{.07f,-.3f},.01f);
    require(std::abs(area(cut(p))-.1495f)<1.e-5f,"Slit was filled");
    remove_ring(p,{0,1,0});
    require(std::abs(area(cut(p))-.1595f)<1.e-5f,"Hole removal");
    insert_corner(p,{0,0,0},{0,.03f});
    require(std::abs(area(cut(p))-.1655f)<1.e-5f,"Corner insertion");
    remove_corner(p,{0,0,1});
    require(std::abs(area(cut(p))-.1595f)<1.e-5f,"Corner removal");
    auto bad=p;
    std::swap(bad.panels[0].rings[0][0],bad.panels[0].rings[0][1]);
    invalid([&]{(void)cut(bad);});
    invalid([&]{sew(p,{0,0,1},{0,0,1},false);});
    invalid([&]{sew(p,{0,99,1},{0,0,1},false);});
    auto paired=draft(b,0);
    const auto joined=paired.seams.size();
    insert_corner(paired,{0,0,8},{.37f,-.29f});
    require(paired.seams.size()==joined-1,"Splitting a seam destroyed unrelated edges");
    require(paired.seams[2].a.corner==10 && paired.seams[2].b.corner==9,"Seam remap");
    sew(paired,{0,0,9},{1,0,8},false);
    require(paired.seams.size()==joined,"Joining edges");
    unpick(paired,{1,0,8});
    require(paired.seams.size()==joined-1,"Unpick");
    auto bad_json=pattern_json(p);
    bad_json["panels"][0]["fabric"]["density"]=-1;
    invalid([&]{(void)read_pattern(bad_json);});
}

void grading(const Body& source) {
    auto other=make_default_character_package("grading","Grading");
    other.body.height_meters=1.91f;
    other.body.hip_width=.68f;
    other.body.leg_length=.61f;
    other.body.shoulder_width=.66f;
    other.body.arm_length=.64f;
    const auto body=mannequin(other);
    for (Id style=0;style<styles.size();++style) {
        auto drawing=draft(source,style);
        const auto ref=draft(body,style);
        set_fabric(drawing.panels.front().fabric,9);
        const auto doc=portable_pattern(drawing,source);
        const auto same=fit_pattern(doc,source);
        require(pattern_json(same)==pattern_json(drawing),"Import changed an identical fit");
        const auto moved=fit_pattern(doc,body);
        require(moved.panels.size()==ref.panels.size() && moved.seams.size()==drawing.seams.size(),
                "Grading changed construction");
        for (Id k=0;k<ref.panels.size();++k) {
            const auto& panel=moved.panels[k];
            require(panel.rings==ref.panels[k].rings && panel.origin==ref.panels[k].origin,
                    "Graded outline differs from target measurements");
            for (Id j=0;j<panel.guides.size();++j)
                require(panel.guides[j].arc==ref.panels[k].guides[j].arc,"Grading lost a placement guide");
        }
        require(moved.panels[0].fabric.thickness==drawing.panels[0].fabric.thickness,
                "Grading replaced the material");
        resize(drawing,body.height);
        require(pattern_json(fit_pattern(doc,body,false))==pattern_json(drawing),"Bypass altered the drawing");
    }
    auto custom=draft(source,0);
    auto& front=custom.panels.front();
    front.rings.push_back({{-.03f,-.21f},{.03f,-.21f},{.03f,-.25f},{-.03f,-.25f}});
    const auto a=front.rings[0][10],b=front.rings[0][11];
    const auto start=glm::mix(a,b,.25f);
    slash(custom,{0,0,10},start,start+V2(0,.07f),.008f);
    const V2 local=front.rings.back().front();
    const auto offset=V3(0,0,.014f);
    custom.pins.push_back({0,local,front.place(local)+offset});
    auto doc=portable_pattern(custom,source);
    const auto moved=fit_pattern(doc,body);
    const auto& panel=moved.panels[0];
    require(panel.rings.size()==2 && panel.rings[0].size()==front.rings[0].size() &&
            panel.rings[1].size()==4 && !cut(moved).faces.empty(),"Grading lost a slit or window");
    const auto pin=moved.pins.back();
    require(pin.local==panel.rings[1][0] &&
        glm::length(pin.target-panel.place(pin.local)-offset*(body.height/source.height))<1.e-5f,
        "Grading detached a manual pin");
    doc["reference"]["block"]="unknown";
    invalid([&]{(void)fit_pattern(doc,body);});
    std::cout<<"Measurement grading, cuts and pins OK"<<std::endl;
}

void layers(const Body& body) {
    // A free rectangle with a window has no garment tags or anatomical guides.
    auto p=draft(body,5);
    auto& panel=p.panels.front();
    panel.rings.push_back({{-.04f,-.11f},{.04f,-.11f},{.04f,-.23f},{-.04f,-.23f}});
    auto& fabric=panel.fabric;
    set_fabric(fabric,8);
    fabric.ease=-.08f;
    fabric.length_ease=.035f;
    require(fabric.lined() && fabric.mass()>fabric.density,"No mass for padding");
    const auto doc=pattern_json(p);
    require(pattern_json(read_pattern(doc))==doc,"Layer settings round trip");
    for (auto field:{"softness","lining","quilt","fill","ease","length_ease","weft","crease"}) {
        auto bad=doc;
        bad["panels"][0]["fabric"][field]=5;
        invalid([&]{(void)read_pattern(bad);});
    }
    auto s=cut(p);
    ClothShell shell;
    shell.build(p,s);
    shell.reset_fill(s);
    const auto n=Id(s.points.size());
    require(s.loft.size()==n && shell.positions.size()>2*n && shell.faces.size()>2*s.faces.size(),
            "Missing lining or closed edge");
    const auto peak=Id(std::max_element(s.loft.begin(),s.loft.end())-s.loft.begin());
    const float initial=s.loft[peak];
    require(initial>.8f*fabric.fill && *std::ranges::min_element(s.loft)<.6f*initial,"Quilt channels");
    std::vector<float> strain(n);
    shell.limit(peak,.005f);
    shell.settle(s,strain);
    const auto compressed=s.loft[peak];
    require(compressed<.005f && glm::length(shell.positions[peak]-shell.positions[n+peak])<.0051f,"Fill compression");
    shell.settle(s,strain);
    require(s.loft[peak]>compressed && s.loft[peak]<initial,"Fill recovery");
    shell.limit(0,.0005f);
    shell.settle(s,strain);
    require(s.gauge[0]<fabric.thickness && s.loft[0]==0,"Lining did not yield after the fill");
    Skin skin(n);
    for (auto& v:skin) v.weights[0]=1;
    Garment g{p,s,skin};
    const auto saved=outfit_json({g});
    auto loaded=read_outfit(saved,body.bones).front();
    require(loaded.sheet.loft==s.loft,"Compression lost on reopen");
    require(loaded.sheet.gauge==s.gauge,"Textile thickness lost on reopen");
    const auto m=mesh(loaded,p.height);
    require(m.indices.size()==shell.faces.size()*3 && m.vertices.size()==shell.positions.size(),"Bake topology mismatch");
    for (Id i=0;i<m.vertices.size();++i) {
        const auto& a=m.vertices[i].position;
        require(glm::length(V3(a[0],a[1],a[2])-shell.positions[i])<1.e-6f,"Preview and bake thickness differ");
        require(m.skin_vertices[i]==g.skin[shell.source[i]],"Expanded skin mismatch");
    }
    require(m.vertices[0].texcoord!=m.vertices[n].texcoord,"Lining UV inherited exterior");
    const auto rim=2*n;
    require(m.vertices[rim].texcoord==m.vertices[n+shell.source[rim]].texcoord,"Binding stretched the topstitch");
    // No limb or garment tags. A sharp kink on a straight, padded edge
    // relaxes, while a cut corner and immobilised endpoints stay put.
    Sheet strip;
    strip.positions={{-.035f,0,0},{0,0,0},{.035f,0,0},{.035f,.06f,0},{-.035f,.06f,0}};
    for (Id i=0;i<strip.positions.size();++i) strip.points.push_back({V2(strip.positions[i]),0,i});
    strip.faces={{0,1,4},{1,3,4},{1,2,3}};
    ClothShell padding;
    padding.build(p,strip);
    padding.reset_fill(strip);
    const auto flat=strip.positions;
    std::array<float,5> free_edges{1,1,1,1,1};
    padding.bend_edges(strip,free_edges);
    require(strip.positions==flat,"Straightening erased a designed corner");
    strip.positions[1].z=.024f;
    const auto kink=strip.positions;
    std::array<float,5> pinned{};
    padding.bend_edges(strip,pinned);
    require(strip.positions==kink,"A fixed hem moved");
    pinned[1]=1;
    padding.bend_edges(strip,pinned);
    require(strip.positions[1].z>0 && strip.positions[1].z<.02f &&
            strip.positions[0]==flat[0] && strip.positions[2]==flat[2],"Padded hem did not flex locally");
    invalid([&]{padding.bend_edges(strip,{});});
    auto bad=saved;
    bad[0]["loft"][0]=.4f;
    invalid([&]{(void)read_outfit(bad,body.bones);});
    bad=saved;
    bad[0]["gauge"][0]=-.001f;
    invalid([&]{(void)read_outfit(bad,body.bones);});
    // The two faces do not touch, but each is thicker than half the
    // available space. Compress both without moving the linings.
    Sheet gap;
    gap.positions={{0,0,0},{.1f,0,0},{0,.1f,0},{0,0,.009f},{.1f,0,.009f},{0,.1f,.009f}};
    for (Id i=0;i<gap.positions.size();++i) gap.points.push_back({V2(gap.positions[i]),0,i});
    gap.faces={{0,1,2},{3,5,4}};
    set_fabric(fabric,0);
    fabric.thickness=.007f;
    shell.build(p,gap);
    shell.reset_fill(gap);
    ClothContact contact;
    contact.build(gap,shell);
    const auto before=gap.positions;
    std::vector<float> margins(6,.008f);
    require(!contact.resolve(gap,margins,.02f,shell,true),"Layer contact moved a clear sheet");
    shell.settle(gap,margins);
    require(shell.positions[0].z<shell.positions[3].z && gap.positions==before,"Opposing thickness overlap");
    require(gap.gauge[0]>.003f && gap.gauge[3]>.003f,"Overcompression of a clear channel");
    require(!contact.resolve(gap,margins,.02f,shell,true,ClothContact::Phase::thickness) &&
            contact.shell_clear(),"Unchanged shell should need no second sweep");
    gap.positions[3]={.02f,.02f,-.001f};
    shell.update(gap);
    const auto crossed=gap.positions,outer=shell.positions;
    require(contact.resolve(gap,margins,.02f,shell,true,ClothContact::Phase::check) &&
            !contact.shell_clear() && contact.moved(0) && contact.moved(3),"Missed a crossing between sheets");
    require(gap.positions==crossed && shell.positions==outer,"A contact check changed the fit");
    gap.positions=before;
    Body plate;
    plate.vertices.resize(3);
    plate.vertices[0].p={-1,0,-1};plate.vertices[1].p={1,0,-1};plate.vertices[2].p={0,0,1};
    plate.faces={{0,1,2}};
    Collider collider;
    collider.build(plate);
    require(collider.intersects(plate,{V3(0,1,0),V3(0,-1,0),V3(.1f,1,0)}),"Missed crossing through face");
    require(!collider.intersects(plate,{V3(0,0,0),V3(0,.1f,0),V3(.1f,1,0)}),"Touch counted as a crossing");
    // A support ridge between the three normal probes cuts the shell,
    // although the lining and all six layer vertices clear it.
    gap.points.resize(3);gap.positions.resize(3);gap.faces.resize(1);
    gap.loft.clear();gap.gauge.clear();
    shell.build(p,gap);
    shell.reset_fill(gap);
    plate.vertices[0].p={.02f,.02f,.003f};plate.vertices[1].p={.02f,.06f,.011f};
    plate.vertices[2].p={.06f,.02f,.011f};
    collider.build(plate);
    const auto hit=[&] {return collider.intersects(plate,{shell.positions[0],shell.positions[1],shell.positions[2]});};
    require(hit(),"Ridge test setup");
    require(!shell.confine(gap,plate,collider),"Reusing stale contact bounds");
    require(!hit() && shell.fitted_depth(gap,0)>.001f && gap.positions[0]==before[0],"Ridge pierced outside");
    std::cout<<"Window, lining, loft compression, recovery, bake geometry and face contact OK"<<std::endl;
}

float radius(const Pattern& p,const Sheet& s) {
    float average=0;
    Id count=0;
    for (Id i=0;i<s.points.size();++i) {
        const auto& panel=p.panels[s.points[i].panel];
        if (panel.sector==0 || panel.fall(s.points[i].local)<.78f) continue;
        const auto x=s.positions[i]-panel.origin;
        average+=std::hypot(x.x,x.z);
        ++count;
    }
    require(count>0,"Missing skirt hem.");
    return average/float(count);
}
void fit_weights(const Simulation& fit,const Garment& garment) {
    Simulation trial;
    Pattern posed;
    const auto& body=fit.body();
    trial.pose(body,garment,{},4,1,true,posed);
    for (int i=0;i<4;++i) trial.step(posed);
    require(trial.learn(fit,garment.skin,0)==garment.skin,"Zero weight fit modified the garment");
    auto learned=garment;
    WeightReport weights;
    learned.skin=trial.learn(fit,garment.skin,.65f,&weights);
    require(weights.changed>0 && weights.poses==4 && weights.points==garment.skin.size(),"Missing weight diagnostics");
    const auto target=trial.sheet().positions;
    require(learned.skin!=garment.skin,"No weights fitted");
    for (Id i=0;i<learned.skin.size();++i) {
        const auto& v=learned.skin[i];
        require(v==learned.skin[garment.sheet.points[i].weld],"Fitted weights split a seam");
        float total=0;
        for (Id k=0;k<4;++k) {
            require(v.weights[k]>=0 && v.weights[k]<=1 && v.joints[k]<body.bones,"Invalid fitted influence");
            total+=v.weights[k];
        }
        require(std::abs(total-1)<.00001f,"Unnormalised fitted weights");
    }
    // Also inspect poses that did not contribute to the target.
    for (Id pose:{4U,1U,3U}) {
        trial.pose(body,garment,{},pose,1,false,posed);
        const auto old=trial.inspect();
        const auto before=trial.sheet().positions;
        trial.pose(body,learned,{},pose,1,false,posed);
        const auto now=trial.inspect();
        require(now.shell_crossings<=old.shell_crossings &&
                now.shell_body_faces<=old.shell_body_faces && now.shell_support_faces<=old.shell_support_faces,
                "Weight fitting introduced a crossing");
        require(now.vertices<=old.vertices && now.centres<=old.centres && now.depth_mm<=old.depth_mm+.005f,
                "Weight fitting deepened body contact");
        if (pose==4) {
            const auto error=[&](const auto& positions) {
                double e=0;
                for (Id i=0;i<target.size();++i) {
                    const auto d=positions[i]-target[i];
                    e+=glm::dot(d,d);
                }
                return e;
            };
            require(error(trial.sheet().positions)<error(before),"Weight fitting did not approach the drape");
        }
    }
    require(fit.sheet().positions==garment.sheet.positions,"Fitting weights changed the bind mesh");
    for (const float blend:{.25f,.75f,1.f,.75f}) {
        trial.pose(body,learned,{},4,blend,true,posed);
        trial.step(posed);
        save_drape(learned.drapes,body.rig,trial.sheet(),trial.motion(),"test",blend==1.f?.142f:-1.f);
    }
    require(learned.drapes.size()==3,"Duplicate pose not replaced");
    const auto json=outfit_json({learned});
    const auto replay=read_outfit(json,body.bones);
    require(outfit_json(replay)==json,"Drape round trip changed sample bytes");
    auto corrupt=json;
    corrupt[0]["drapes"][0]["affine_and_points_f32"]="ff";
    invalid([&]{(void)read_outfit(corrupt,body.bones);});
    corrupt=json;
    corrupt[0]["drapes"][0]["time_seconds"]=-2;
    invalid([&]{(void)read_outfit(corrupt,body.bones);});
    auto turned=json;
    const auto root=learned.sheet.points.front().weld;
    auto& turns=turned[0]["drapes"][0]["turns"];
    turns=nlohmann::json::array({{root,{0.f,0.f,1.f}}});
    const auto directed=read_outfit(turned,body.bones);
    require(outfit_json(directed)==turned,"A fold direction did not survive reloading");
    const auto& adjusted=directed.front();
    trial.pose(body,adjusted,{},4,.25f,false,posed,{},0,true);
    const auto fibre=trial.shell().positions[root]-trial.sheet().positions[root];
    const auto& point=adjusted.drapes.front()->points[root];
    require(glm::length(fibre-V3(0,0,point.gauge+point.loft))<1.e-5f,
            "Turning a fibre changed its thickness or missed the welded corner");
    turns[0][1]={0,0,0};
    invalid([&]{(void)read_outfit(turned,body.bones);});
    turns[0]={UINT32_MAX,{0,1,0}};
    invalid([&]{(void)read_outfit(turned,body.bones);});
    turns=nlohmann::json::array({{root,{0,1,0}},{root,{0,1,0}}});
    invalid([&]{(void)read_outfit(turned,body.bones);});
    trial.pose(body,learned,{},4,.5f,false,posed);
    const auto mix=drape_mix(learned.drapes,body.rig,trial.motion());
    require(std::abs(mix[0]-.5f)<1.e-4f && std::abs(mix[1]-.5f)<1.e-4f &&
            mix[2]<1.e-4f,"Drape interpolation missed adjacent poses");
    trial.pose(body,learned,{},0,1,false,posed,{},0,true);
    for (Id i=0;i<learned.sheet.positions.size();++i)
        require(glm::length(trial.sheet().positions[i]-learned.sheet.positions[i])<1.e-6f,
                "Correctives changed the bind drape");
    invalid([&]{save_drape(learned.drapes,body.rig,trial.sheet(),trial.motion(),"bind");});
    const auto geometry=mesh(learned,body.height);
    CharacterMeshBuildResult cooked;
    cooked.vertices=geometry.vertices;
    cooked.indices=geometry.indices;
    cooked.skeleton=body.rig;
    cooked.skin_vertices=geometry.skin_vertices;
    cooked.submeshes.push_back({names.at(learned.pattern.slot),CharacterPaintTarget::outfit_primary,0,
                                Id(cooked.indices.size()),0});
    std::vector<std::uint8_t> payload;
    DrapeBake bake;
    bake.prepare(cooked,payload,{learned});
    require(payload.size()==16+12*6*geometry.vertices.size() && cooked.skeleton.bones.size()==body.bones+6,
            "Missing baked shape channels");
    auto clips=bake.tests();
    require(clips.size()==3,"Wrong number of test clips");
    bake.drive(clips.back());
    const auto& sampled=clips.back().tracks.back().translations;
    require(std::ranges::any_of(sampled,[](const auto& key){return key.time==.142f;}),
            "Missing off-grid key at exact capture time");
    for (std::size_t k=1;k<sampled.size();++k)
        require(sampled[k-1].time<sampled[k].time,"Duplicate or unordered clip keys");
    for (float t:{0.f,.5f,1.f,1.5f,2.f}) {
        SkeletonPose sample;
        sample_animation_clip(cooked.skeleton,clips.back(),t,false,sample);
        compute_skinning_matrices(cooked.skeleton,sample);
        const auto v=[&](Id index){return sample.skin_matrices[body.bones+index][3].x;};
        if (t==1) require(std::abs(v(4)-1)<1.e-4f && v(4)==v(5),"Exported morph pair not driven together");
        else if (t==0 || t==2) require(v(0)+v(2)+v(4)<1.e-4f,"Morph changed the rest pose");
        else require(std::abs(v(0)-.5f)<1.e-3f && std::abs(v(2)-.5f)<1.e-3f,"Baked clip lost an intermediate shape");
    }
    std::cout<<"Weight fitting, welds, shell contacts and seat in other poses OK"<<std::endl;
}
void fit(Simulation& sim,const Collider& collider,Id style) {
    const auto& body=sim.body();
    auto p=draft(body,style);
    require(pattern_json(p)==pattern_json(read_pattern(pattern_json(p))),"Pattern round trip");
    sim.reset(p);
    const auto before=sim.sheet().positions;
    for (int i=0;i<100;++i) sim.step(p);
    auto g=sim.bake(p);
    if (p.formed) require(before==g.sheet.positions,"Form changed under gravity");
    else require(before!=g.sheet.positions,"Gravity");
    const auto m=mesh(g,body.height);
    require(m.indices.size()>3*g.sheet.faces.size(),"Hems");
    require(m.skin_vertices.size()==m.vertices.size(),"Skin");
    const auto o=read_outfit(outfit_json({g}),body.bones);
    require(o.front().sheet.positions==g.sheet.positions,"Position round trip");
    require(o.front().skin==g.skin,"Weight round trip");
    float low=10, high=-10;
    Id inside=0;
    for (Id i=0;i<g.sheet.positions.size();++i) {
        const auto& v=g.sheet.points[i];
        const auto x=g.sheet.positions[i];
        require(x==g.sheet.positions[v.weld] && g.skin[i]==g.skin[v.weld],"Split seam");
        low=std::min(low,x.y);high=std::max(high,x.y);
        auto hit=collider.nearest(body,x);
        if (glm::dot(x-hit.p,hit.n)<-.001f) ++inside;
    }
    for (auto& v:m.vertices) {
        float dot=0;
        for (Id k=0;k<3;++k) dot+=v.normal[k]*v.tangent[k];
        if (!(std::abs(dot)<.001f && v.texcoord[0]>=0 && v.texcoord[0]<=1 &&
            v.texcoord[1]>=0 && v.texcoord[1]<=1)) {
            std::cerr<<"Tangent error "<<dot<<" UV "<<v.texcoord[0]<<", "<<v.texcoord[1]<<std::endl;
            require(false,"Invalid baked vertex");
        }
    }
    std::cout<<styles[style]<<" points "<<g.skin.size()<<" y "<<low<<" .. "<<high<<" inside "<<inside
        <<" speed "<<sim.speed()<<" max strain "<<*std::ranges::max_element(sim.strain())<<std::endl;
    if (style>=first_accessory) {
        const auto check=sim.inspect();
        std::cout<<"  Bind body "<<check.shell_body_faces<<" inner "<<check.crossings<<" self "<<check.shell_crossings<<std::endl;
        require(!inside && !check.shell_body_faces && !check.shell_crossings,"Accessory intersects in bind");
        const auto bounds=measures(style);
        auto d=p.dimensions;
        d[0]=bounds[0].high+1;
        invalid([&]{(void)resize_accessory(p,body,d);});
        d[0]=bounds[0].low;
        auto custom=p;
        custom.panels.front().fabric.color={.42f,.34f,.11f};
        auto adjusted=resize_accessory(custom,body,d);
        require(adjusted.panels.front().fabric.color==custom.panels.front().fabric.color &&
            adjusted.dimensions==d,"Lost material or custom size");
        require(!cut(adjusted,&body).faces.empty(),"No resized geometry");
        if (p.slot==6) {
            ClothShell outer;
            outer.build(p,g.sheet);
            const auto tassels=garment_details(p,g.sheet,outer,g.skin);
            require(!tassels.faces.empty() && m.indices.size()==(outer.faces.size()+tassels.faces.size())*3,
                    "Lost the fringe on bake");
            for (auto& v:tassels.vertices) {
                require(v.source<g.skin.size() && v.surface==TrimSurface::fringe &&
                    p.panels[g.sheet.points[v.source].panel].fringe>0,"Invalid fringe attachment");
                require(glm::length(v.p-outer.positions[v.source])<.09f,"Fringe detached from the hem");
            }
            auto plain=p;
            for (auto& piece:plain.panels) piece.fringe=0;
            require(!has_details(plain) && garment_details(plain,g.sheet,outer,g.skin).faces.empty(),
                    "Fringe is still present after trimming");
            auto doc=pattern_json(p);
            doc["panels"].back()["fringe"]=-1;
            invalid([&]{(void)read_pattern(doc);});
        }
        if (p.slot==3) {
            ClothShell outer;
            outer.build(p,g.sheet);
            const auto details=garment_details(p,g.sheet,outer,g.skin);
            require(!details.faces.empty() && m.indices.size()==(outer.faces.size()+details.faces.size())*3,
                    "Missing shoe geometry in bake");
            bool lugs=false,laces=false,hardware=false;
            for (const auto& v:details.vertices) {
                require(v.source<g.skin.size() && std::abs(glm::length(v.n)-1)<.001f,"Invalid attachment");
                const auto& sk=v.skin;
                float sum=0;
                const auto& side=p.panels[g.sheet.points[v.source].panel];
                for (Id k=0;k<4;++k) sum+=sk.weights[k];
                require(std::abs(sum-1)<.0001f && std::abs(glm::dot(v.n,v.t))<.001f,"Invalid detail frame or skin");
                if (v.surface==TrimSurface::rubber) {
                    require(influence(sk,side.leg*body.left_sign>0?25:29)==1.f,"Detached lug");
                    if (v.p.y<low-.002f) lugs=true;
                }
                if (v.surface==TrimSurface::cord) laces=true;
                if (v.surface==TrimSurface::brass) hardware=true;
            }
            require(lugs && laces && hardware,"Missing lacing, hardware or relief");
            if (p.footwear.tie && p.footwear.cuff>20) {
                // The normal layer report tests the shell. Check the actual
                // knot, eyelets and collar as well, including the lining.
                Simulation over;
                over.set_body(body);
                const auto trousers=jeans(body);
                over.layers({g},trousers.slot);
                over.reset(trousers);
                for (int j=0;j<72;++j) over.step(trousers);
                const auto& surface=over.shell();
                Body cloth;
                cloth.faces=surface.faces;
                for (Id j=0;j<surface.positions.size();++j)
                    cloth.vertices.push_back({surface.positions[j],surface.normals[j],{}});
                Collider collision;
                collision.build(cloth);
                for (const auto& t:details.faces)
                    require(!collision.intersects(cloth,{details.vertices[t[0]].p,details.vertices[t[1]].p,
                        details.vertices[t[2]].p}),"Boot trim crosses the fitted trouser leg");
            }
            auto alt=p;
            alt.footwear.compact=true;
            require(garment_details(alt,g.sheet,outer,g.skin).faces.size()<details.faces.size(),"No detail reduction");
            auto recut=p;
            for (auto& panel:recut.panels) if (panel.sole) panel.guides[2].y+=.0003f;
            const auto sliced=garment_details(recut,g.sheet,outer,g.skin);
            require(std::ranges::any_of(sliced.vertices,[](const auto& v){return v.surface==TrimSurface::rubber;}),
                    "Tread lost when the contact guide runs between grid points");
            alt.footwear.tread=alt.footwear.lacing=0;
            alt.footwear.cuff=alt.footwear.welt=0;
            require(garment_details(alt,g.sheet,outer,g.skin).faces.empty(),"Smooth slip-on has attachments");
            alt.footwear={};alt.footwear.lacing=2;alt.footwear.tread=2;alt.footwear.pairs=3;
            alt.footwear.tie=false;alt.footwear.rows=7;alt.footwear.depth=9;
            require(garment_details(alt,g.sheet,outer,g.skin).faces.size()<details.faces.size(),"Settings ignored");
            require(resize_accessory(alt,body,d).footwear==alt.footwear,"Resizing lost attachments");
            auto doc=pattern_json(alt);
            doc["footwear"]["pairs"]=0;
            invalid([&]{(void)read_pattern(doc);});
            doc["footwear"]["pairs"]=4;
            doc["footwear"]["depth"]=800;
            invalid([&]{(void)read_pattern(doc);});
            bool left=false,right=false;
            for (Id i=0;i<g.skin.size();++i) {
                const auto& panel=p.panels[g.sheet.points[i].panel];
                if (!panel.sole) continue;
                const bool is_left=panel.leg*body.left_sign>0;
                require(influence(g.skin[i],is_left?25:29)==1.f,"Sole bent or attached to opposite foot");
                if (is_left) left=true; else right=true;
            }
            require(left && right && std::abs(low)<.002f,"Missing or elevated sole");
        }
        Simulation step;
        Pattern active;
        step.pose(body,g,{},3,1,false,active);
        const auto posed=step.inspect();
        require(!posed.shell_body_faces && !posed.shell_crossings,"Accessory intersects during Step");
        std::cout<<"  Step body "<<posed.shell_body_faces<<" self "<<posed.shell_crossings
            <<" depth "<<posed.depth_mm<<std::endl;
    } else require(high>body.hips && low>=0 && inside==0,"Garment lost body contact");
    sim.reset(p,&g);
    require(g.sheet.positions==sim.sheet().positions,"Reopen changed a baked drape");
    if (style==7) fit_weights(sim,g);
    if (style==6) {
        sim.reset(p);
        for (int i=0;i<160;++i) sim.step(p);
        const float supported=radius(p,sim.sheet());
        for (auto& panel:p.panels) panel.hoop=0;
        sim.reset(p);
        for (int i=0;i<160;++i) sim.step(p);
        const float taffeta=radius(p,sim.sheet());
        const auto stiff=sim.sheet().positions;
        for (auto& panel:p.panels) set_fabric(panel.fabric,1);
        sim.reset(p);
        for (int i=0;i<160;++i) sim.step(p);
        const float soft=radius(p,sim.sheet());
        std::cout<<"Mean lower skirt radius, taffeta with hoop "<<supported<<", taffeta alone "<<taffeta
            <<", silk alone "<<soft<<std::endl;
        require(supported>taffeta+.025f,"Petticoat did not increase volume");
        require(stiff!=sim.sheet().positions,"Material presets did not alter the drape");
    }
    if (style==0) {
        const auto tex=textures(g,128);
        g.pattern.panels[0].fabric.color={1,0,0};
        auto recolored=textures(g,128);
        require(tex.base_color_rgba!=recolored.base_color_rgba,"Tint did not bake");
        g.pattern.panels[0].fabric.weave=4;
        require(textures(g,128).base_color_rgba!=recolored.base_color_rgba,"Weave did not bake");
        auto bad=outfit_json(o);
        bad[0]["triangles"][0][0]=UINT32_MAX;
        invalid([&]{(void)read_outfit(bad,body.bones);});
        bad=outfit_json(o);
        bad[0]["vertices"][0][4][0]=body.bones;
        invalid([&]{(void)read_outfit(bad,body.bones);});
        const auto initial=g.sheet.positions;
        const auto picked=Id(std::min_element(initial.begin(),initial.end(),
            [](V3 a,V3 b){return a.y<b.y;})-initial.begin());
        const auto goal=initial[picked]+V3(.04f,.06f,.03f);
        sim.grab(picked,goal,.06f);
        for (int i=0;i<20;++i) sim.step(p);
        sim.release();
        require(glm::length(sim.sheet().positions[picked]-goal)<.025f,"3D pull");
        p.pins.push_back({g.sheet.points[picked].panel,g.sheet.points[picked].local,sim.sheet().positions[picked]});
        sim.pins(p);
        for (int i=0;i<12;++i) sim.step(p);
        require(glm::length(sim.sheet().positions[picked]-p.pins.back().target)<.005f,"Pin drift");
    }
}
}
namespace nane::tailoring {void check_playback(const char*,const char*,int);}
int main(int argc,char** argv) try {
    if (argc==5 && std::string_view(argv[1])=="--playback") {
        check_playback(argv[2],argv[3],std::stoi(argv[4]));
        return 0;
    }
    if (argc==2 && std::string_view(argv[1])=="--accessories") {
        Simulation sim;
        sim.set_body(mannequin(make_default_character_package("fit","Fit")));
        Collider c;
        c.build(sim.body());
        grading(sim.body());
        for (Id i=first_accessory;i<styles.size();++i) fit(sim,c,i);
        return 0;
    }
    require(argc==1,"Expected --playback <editable> <export> <intervals per second>.");
    strict_crossings();
    check_tailoring_editor();
    auto pkg=make_default_character_package("fit","Fit");
    Simulation sim;
    sim.set_body(mannequin(pkg));
    Collider collider;
    collider.build(sim.body());
    cutting(sim.body());
    grading(sim.body());
    layers(sim.body());
    for (Id i=0;i<styles.size();++i) fit(sim,collider,i);
    pkg.body.detail_tier=CharacterDetailTier::high;
    const auto high=mannequin(pkg);
    require(high.bones==character_total_bone_count && high.rig.bones.size()==high.bones,"Unstable garment palette");
    for (auto& v:high.vertices) for (auto j:v.skin.joints) require(j<high.bones,"Missing detail joint remap");
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
