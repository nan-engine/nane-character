#include "tailoring.hpp"
#include "character_package.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <stdexcept>

namespace nane::tailoring {
namespace {
float sq(V3 v) { return glm::dot(v,v); }
V3 unit(V3 v, V3 fallback={0,1,0}) { return sq(v)>1.e-16f?v/std::sqrt(sq(v)):fallback; }
V3 xyz(std::array<float,3> v) { return {v[0],v[1],v[2]}; }
template<class M> Body extract(const M& model, bool soma, float height) {
    Body result;
    result.soma=soma;
    result.bones=Id(model.skeleton.bones.size());
    result.rig=model.skeleton;
    const auto joint=[&](Id i) { return V3(glm::inverse(model.skeleton.bones.at(i).inverse_bind_matrix)[3]); };
    const auto left=joint(soma?11:8),right=joint(soma?17:16);
    result.shoulders=.5f*(left.y+right.y);
    result.hips=joint(soma?0:1).y;
    result.half_shoulder=.5f*std::abs(left.x-right.x);
    result.left_sign=joint(soma?22:23).x>0?1.f:-1.f;
    float top=0;
    std::vector<Id> remap(model.vertices.size(),UINT32_MAX);
    for (const auto& part:model.submeshes) {
        if (part.name!="skin" && !(soma && (part.name=="surface" || part.name=="hands"))) continue;
        for (auto k=part.first_index;k<part.first_index+part.index_count;k+=3) {
            Triangle t{};
            for (Id j=0;j<3;++j) {
                const Id i=model.indices.at(k+j);
                auto& index=remap.at(i);
                if (index==UINT32_MAX) {
                    index=Id(result.vertices.size());
                    auto& v=model.vertices[i];
                    const auto pos=xyz(v.position);
                    top=std::max(top,pos.y);
                    result.vertices.push_back({pos,unit(xyz(v.normal)),model.skin_vertices.at(i)});
                }
                t[j]=index;
            }
            result.faces.push_back(t);
        }
    }
    result.height=height>0 ? height:top;
    if (result.faces.empty() || !(result.height>=.6f && result.height<=3 && result.hips<result.shoulders))
        throw std::runtime_error("Missing or incompatible fitting surface.");
    return result;
}

// Closest point on a triangle, retaining barycentrics for weight transfer.
V3 barycentric(V3 p,V3 a,V3 b,V3 c) {
    const auto u=b-a,v=c-a;
    const auto n=glm::cross(u,v);
    if (sq(n)>1.e-18f) {
        const float x=glm::dot(glm::cross(p-a,v),n)/sq(n);
        const float y=glm::dot(glm::cross(u,p-a),n)/sq(n);
        if (x>=0 && y>=0 && x+y<=1) return {1-x-y,x,y};
    }
    const auto edge=[p](V3 x,V3 y){return std::clamp(glm::dot(p-x,y-x)/std::max(1.e-18f,sq(y-x)),0.f,1.f);};
    const float i=edge(a,b),j=edge(b,c),k=edge(c,a);
    const auto d0=sq(p-glm::mix(a,b,i)), d1=sq(p-glm::mix(b,c,j)), d2=sq(p-glm::mix(c,a,k));
    if (d0<=d1 && d0<=d2) return {1-i,i,0};
    return d1<=d2 ? V3{0,1-j,j} : V3{k,0,1-k};
}
float box_distance(V3 p,V3 lo,V3 hi) { return sq(p-glm::clamp(p,lo,hi)); }
V2 extent(const Body& body,float low,float high) {
    V2 r{};
    for (const auto& v:body.vertices) {
        if (v.p.y<low || v.p.y>high) continue;
        Id j=v.skin.joints[0];
        if (body.soma ? ((j>=11 && j<=15) || (j>=17 && j<=21) || j>=30)
                      : ((j>=8 && j<=14) || (j>=16 && j<=22) || (j>=31 && j<=34))) continue;
        if (std::abs(v.p.x)>.155f*body.height) continue;
        r=glm::max(r,glm::abs(V2(v.p.x,v.p.z)));
    }
    return glm::max(r,V2(.078f,.059f)*body.height);
}

struct Section {
    float width, depth, center;
    float quarter() const {
        // One quarter of the perimeter of an ellipse.
        return .78539816f*(3*(width+depth)-std::sqrt((3*width+depth)*(width+3*depth)));
    }
};
Section trunk(const Body& b,float level) {
    const auto h=b.height/1.78f;
    float x=0,back=10,front=-10;
    for (const auto& v:b.vertices) {
        if (std::abs(v.p.y-level)>.018f*h || std::abs(v.p.x)>.24f*h) continue;
        const auto joint=v.skin.joints[0];
        if (b.soma ? joint>=11 : joint>=8) continue;
        x=std::max(x,std::abs(v.p.x));
        back=std::min(back,v.p.z);
        front=std::max(front,v.p.z);
    }
    if (x<.065f*h || front-back<.095f*h) return {.154f*h,.119f*h,0};
    return {x+.009f*h,(front-back)*.5f+.009f*h,(front+back)*.5f};
}

void gown(Pattern& p,const Body& b) {
    const auto h=b.height/1.78f;
    const auto torso=b.shoulders-b.hips;
    const auto seat=b.hips+torso*.374f;
    const auto waist=trunk(b,seat);
    const auto chest=trunk(b,b.hips+torso*.707f);
    const float band=.055f*h, y=b.shoulders+.121f*h, length=y-seat-band;
    const float hem=waist.quarter(),w=std::max(.97f*hem,.924f*chest.quarter());
    const float strap=std::clamp(.82f*b.half_shoulder,.132f*h,.17f*h), neck=strap-.048f*h;
    const float under=std::min(.259f*h,length*.71f);
    constexpr Id sections=8;
    constexpr float pi=3.14159265f;
    const float radius=2*hem/pi;
    p.spacing=.024f*h;
    p.arm_space=true;
    const auto panel=[&](std::string name,Ring outline,V3 origin,float wrap,bool back,Id material,V3 tint)->Panel& {
        auto& piece=p.panels.emplace_back(Panel{std::move(name),{std::move(outline)},origin,0,wrap,back,{}});
        set_fabric(piece.fabric,material);
        piece.fabric.color=tint;
        return piece;
    };
    // The straps, curved neckline and side shaping form a fitted bodice.
    // Separate sash panels take the load at the measured waist.
    for (bool back:{false,true}) {
        const float neckline=std::min(under*.75f,(back?.118f:.117f)*h);
        auto& bodice=panel(back?"Bodice back":"Bodice front",{
            {-strap,-.012f*h},{-neck,0},{-.925f*neck,-neckline*.73f},
            {-.79f*neck,-neckline*.91f},{-.52f*neck,-neckline*.98f},{-.26f*neck,-neckline},
            {0,-neckline*(back?1.f:1.095f)},{.26f*neck,-neckline},{.52f*neck,-neckline*.98f},
            {.79f*neck,-neckline*.91f},{.925f*neck,-neckline*.73f},{neck,0},{strap,-.012f*h},
            {strap*.925f,-under*.55f},{strap*1.04f,-under*.84f},{w*.822f,-under*.975f},
            {w,-under},{glm::mix(w,hem,.68f),-glm::mix(under,length,.57f)},{hem,-length},
            {-hem,-length},{-glm::mix(w,hem,.68f),-glm::mix(under,length,.57f)},
            {-w,-under},{-w*.822f,-under*.975f},{-strap*1.04f,-under*.84f},{-strap*.925f,-under*.55f}},
            {0,y,chest.center},w/1.5707963f,back,0,{.075f,.245f,.295f});
        bodice.fabric.bend=.26f;
        bodice.fabric.stretch=.23f;
        bodice.fabric.roughness=.59f;
        bodice.binding=.006f*h;
    }
    for (Id i:{0U,11U,16U,17U,19U,20U}) sew(p,{0,0,i},{1,0,i},false);
    for (Id i=0;i<2;++i) {
        Ring sash{{-hem,0},{hem,0}};
        for (Id j=0;j<=sections;++j) {
            const auto angle=pi*(.5f-float(j)/sections);
            sash.push_back({hem*(1.f-2.f*float(j)/sections),-band});
            if (!i || (j>0 && j<sections)) {
                const auto x=waist.width*std::sin(angle),z=waist.depth*std::cos(angle);
                p.pins.push_back({2+i,sash.back(),{x,seat,waist.center+(i?-z:z)}});
            }
        }
        auto& belt=panel(i?"Sash back":"Sash front",std::move(sash),{0,seat+band,waist.center},radius,i!=0,
                         4,{.052f,.14f,.165f});
        belt.fabric.weave=6;
        belt.fabric.repeat=band;
        sew(p,{i,0,18},{2+i,0,0},true);
    }
    for (Id k:{1U,sections+2}) sew(p,{2,0,k},{3,0,k},false);
    // Two equal annular sectors. The inner and outer hems follow concentric
    // arcs, so the drop at a side seam matches the drop at the centre.
    constexpr float sector=2.04f;
    constexpr Id rim=40;
    const float inner=hem*2/sector, outer=inner+seat-.048f*h;
    for (Id i=0;i<2;++i) {
        Ring skirt;
        const auto arc=[&](float r,Id steps,float direction) {
            for (Id j=0;j<=steps;++j) {
                const auto angle=direction*sector*(float(j)/steps-.5f);
                skirt.emplace_back(r*std::sin(angle),inner-r*std::cos(angle));
            }
        };
        arc(inner,sections,1);
        arc(outer,rim,-1);
        auto& piece=panel(i?"Skirt back":"Skirt front",std::move(skirt),{0,seat,waist.center*.36f},
                          radius,i!=0,4,{.095f,.345f,.365f});
        piece.sector=sector;
        piece.skirt_skin=true;
        piece.gathers=8;
        piece.hoop=.46f*h;
        piece.fabric.bend=.31f;
        piece.fabric.recovery=.46f;
        piece.fabric.damping=.32f;
        piece.binding=.029f*h;
        for (Id j=0;j<sections;++j) sew(p,{2+i,0,sections+1-j},{4+i,0,j},true);
    }
    for (Id k:{sections,sections+rim+1}) sew(p,{4,0,k},{5,0,k},false);
    for (float side:{-1.f,1.f}) {
        const float x=side*.5f*(neck+strap);
        float top=b.shoulders+.045f*h;
        for (const auto& v:b.vertices)
            if (std::abs(v.p.x-x)<.021f*h && std::abs(v.p.z)<.023f*h && v.p.y<y+.02f*h)
                top=std::max(top,v.p.y);
        p.pins.push_back({0,{x,-.006f*h},{x,top+.008f*h,0}});
    }
}
} // namespace

Body mannequin(const CharacterPackage& source) {
    auto pkg=source;
    pkg.tailored.clear();
    pkg.wardrobe={};
    pkg.wardrobe.hair_style=HairStyle::bald;
    pkg.wardrobe.studio_underwear=false;
    pkg.gnm_head.clear();
    auto body=extract(build_character_mesh(pkg),false,pkg.body.height_meters);
    // High detail adds eyelid joints. A garment must keep working after
    // changing tiers, so expose only the shared template skeleton.
    if (body.bones>character_total_bone_count) {
        for (auto& vertex:body.vertices) for (auto& j:vertex.skin.joints) {
            while (j>=character_total_bone_count) {
                const auto parent=body.rig.bones.at(j).parent_index;
                if (parent<0 || parent>=int(j)) throw std::runtime_error("Invalid detail joint.");
                j=std::uint16_t(parent);
            }
        }
        body.bones=character_total_bone_count;
        body.rig.bones.resize(body.bones);
    }
    return body;
}
Body mannequin(const CookedModelAsset& model) { return extract(model,true,0); }
V3 Body::joint(Id bone) const {return V3(glm::inverse(rig.bones.at(bone).inverse_bind_matrix)[3]);}

float arm_clearance(const Outfit& clothes,const CookedSkeletonAsset& skeleton,float height) {
    if (clothes.empty() || skeleton.bones.size()<=16) return 0;
    // Estimate the swept hand corridor for the template's procedurally
    // generated idle and locomotion. Imported animation tracks stay intact.
    const V3 shoulder=glm::inverse(skeleton.bones[8].inverse_bind_matrix)[3];
    float degrees=0;
    for (const auto& garment:clothes) {
        if (!garment.pattern.arm_space) continue;
        for (Id i=0;i<garment.sheet.points.size();++i) {
            if (!garment.pattern.panels[garment.sheet.points[i].panel].skirt_skin) continue;
            const auto v=garment.sheet.positions[i]*(height/garment.pattern.height);
            if (v.y<.354f*height || v.y>.545f*height || std::abs(v.z)>.13f*height) continue;
            const auto distance=std::abs(v.x)+.032f*height-std::abs(shoulder.x);
            degrees=std::max(degrees,glm::degrees(std::atan2(distance,shoulder.y-v.y)));
        }
    }
    return std::min(29.f,degrees);
}

void set_fabric(Fabric& f,Id preset) {
    struct Properties {
        float mm,stretch,bend,mass,recovery,damping,rough;Id weave;
        float weft=-1,crease=0,lining=0,fill=0,softness=.72f,quilt=0;
    };
    static constexpr std::array<Properties,fabrics.size()> table{{
        {1.6f,.08f,.35f,190,.28f,.24f,.81f,0},
        {.31f,.11f,.035f,65,.09f,.15f,.42f,3},
        {1.2f,.79f,.13f,155,.92f,.32f,.79f,2},
        {2.1f,.036f,.68f,415,.18f,.48f,.88f,1,.105f,.62f},
        {.68f,.025f,.92f,126,.86f,.16f,.55f,3},
        {4.1f,.23f,.49f,485,.37f,.78f,.95f,0},
        {.44f,.14f,.77f,44,.79f,.52f,.68f,0},
        {1.7f,.085f,.43f,205,.57f,.48f,.73f,3,.135f,.10f,.0012f,.021f,.76f,0},
        {1.6f,.08f,.31f,173,.60f,.55f,.64f,3,.12f,.085f,.0011f,.034f,.85f,.125f},
        {3.2f,.023f,.76f,550,.12f,.61f,.91f,1,.058f,.82f}
    }};
    const auto& a=table.at(preset);
    f.thickness=a.mm*.001f; f.stretch=a.stretch; f.bend=a.bend; f.density=a.mass;
    f.recovery=a.recovery; f.damping=a.damping; f.roughness=a.rough;
    f.weft=a.weft;f.crease=a.crease;f.lining=a.lining;f.fill=a.fill;f.softness=a.softness;f.quilt=a.quilt;
    if (f.weave!=5) f.weave=a.weave;
}

static Pattern draft_block(const Body& b,Id style) {
    if (style>=styles.size()) throw std::runtime_error("Unknown pattern.");
    if (style>=first_accessory) {
        Dimensions values{};
        Id i=0;
        for (auto m:measures(style)) values[i++]=m.initial;
        return accessory(b,style,values);
    }
    if (style==7) return jeans(b);
    if (style==8) return jacket(b);
    Pattern p;
    const float h=b.height/1.78f;
    p.height=b.height;
    p.spacing=.022f*h;
    if (style==6) {
        gown(p,b);
        return p;
    }
    const float depth=b.shoulders-b.hips;
    const auto chest=extent(b,b.hips+depth*.42f,b.shoulders-.065f*h);
    const auto hip=extent(b,b.hips-.12f*h,b.hips+.06f*h);
    const float y=b.shoulders+.131f*h;
    const float shoulder=std::clamp(b.half_shoulder,.15f*h,.23f*h);
    const float neck=.086f*h;
    const auto width=[&](V2 r){return 1.6f*(r.x+r.y)*.5f+.028f*h;};
    const auto create=[&](std::string name,Ring outline,V3 anchor,float radius,bool back) {
        Panel piece{std::move(name),{std::move(outline)},anchor,0,radius,back,{}};
        if (back) piece.fabric.color={.15f,.35f,.43f};
        p.panels.push_back(std::move(piece));
    };
    if (style<3) {
        const float w=width(chest)+(style==1?.027f*h:0);
        const float hem=std::max(width(hip),w)+(style==2?.123f*h:style==1?.025f*h:0);
        const float length=y-b.hips+(style==2?.425f:style==1?.17f:.04f)*h;
        const float under=-.255f*h;
        const float waist=-std::max(.282f*h,.70f*depth);
        for (bool back:{false,true}) {
            const float drop=(back?.093f:.152f)*h;
            create(back?"Back":"Front",{
                {-shoulder,-.032f*h},{-neck,0},{-.68f*neck,-.78f*drop},{0,-drop},
                {.68f*neck,-.78f*drop},{neck,0},{shoulder,-.032f*h},
                {.90f*shoulder,-.135f*h},{w,under},{w*.95f,waist},{hem,-length},
                {-hem,-length},{-.95f*w,waist},{-w,under},{-.90f*shoulder,-.135f*h}},
                {0,y,0},w/1.57f,back);
            p.panels.back().skirt_skin=style==2;
        }
        for (Id i:{0U,5U,8U,9U,11U,12U}) sew(p,{0,0,i},{1,0,i},false);
        for (float side:{-1.f,1.f}) {
            const float x=side*(neck+.36f*(shoulder-neck));
            float seat=b.shoulders+.05f*h;
            for (const auto& v:b.vertices) {
                if (std::abs(v.p.x-x)<.022f*h && std::abs(v.p.z)<.026f*h && v.p.y<y+.02f*h)
                    seat=std::max(seat,v.p.y);
            }
            p.pins.push_back({0,{x,-.012f*h},{x,seat+.008f*h,0}});
        }
    } else if (style==3) {
        p.slot=1;
        const float w=width(hip),bottom=w+.125f*h;
        const float top=b.hips+.119f*h;
        for (bool back:{false,true}) {
            create(back?"Back skirt":"Front skirt",{{-w,0},{0,0},{w,0},{bottom,-.61f*h},{-bottom,-.61f*h}},
                {0,top,0},w/1.5707963f,back);
            auto& piece=p.panels.back();
            piece.skirt_skin=true;
            piece.fabric.color={.19f,.26f,.39f};
            piece.fabric.weave=1;
            for (int i=-4;i<=4;++i) {
                const float angle=float(i)*.39269908f;
                p.pins.push_back({Id(back),{w*float(i)*.25f,0},
                    {(hip.x+.012f*h)*std::sin(angle),top,(hip.y+.012f*h)*std::cos(angle)*(back?-1.f:1.f)}});
            }
        }
        sew(p,{0,0,2},{1,0,2},false);
        sew(p,{0,0,4},{1,0,4},false);
    } else {
        p.slot=2;
        const float z=chest.y+.038f*h;
        if (style==4) {
            create("Cape",{{-shoulder,0},{0,-.04f*h},{shoulder,0},{.455f*h,-1.04f*h},{-.455f*h,-1.04f*h}},
                {0,y-.068f*h,-z},0,true);
            p.panels[0].fabric.color={.53f,.14f,.16f};
            for (float side:{-1.f,1.f}) p.pins.push_back({0,{side*shoulder,0},
                {side*shoulder*.88f,y-.099f*h,-.081f*h}});
        } else {
            create("Panel",{{-.2f*h,0},{.2f*h,0},{.2f*h,-.44f*h},{-.2f*h,-.44f*h}},
                {0,y-.13f*h,z},0,false);
            for (float side:{-1.f,1.f}) p.pins.push_back({0,{side*.2f*h,0},{side*.2f*h,y-.13f*h,z}});
        }
    }
    return p;
}

Pattern draft(const Body& b,Id style) {
    auto p=draft_block(b,style);
    p.block=style;
    return p;
}

void resize(Pattern& p,float height) {
    const float r=height/p.height;
    for (auto& panel:p.panels) {
        panel.origin*=r;
        panel.wrap*=r;
        panel.fringe=std::min(.25f,panel.fringe*r);panel.hoop*=r;
        panel.binding=std::min(.1f,panel.binding*r);
        for (auto& guide:panel.guides) {
            guide.left*=r;guide.right*=r;guide.y*=r;
            for (auto& v:guide.arc) v*=r;
        }
        for (auto& ring:panel.rings) for (auto& v:ring) v*=r;
    }
    for (auto& pin:p.pins) {pin.local*=r;pin.target*=r;}
    p.spacing=std::clamp(p.spacing*r,.009f,.08f);
    p.height=height;
}

void Collider::build(const Body& b) {
    if (b.faces.empty()) throw std::runtime_error("Empty collision mesh.");
    nodes_.clear();
    order_.resize(b.faces.size());
    std::iota(order_.begin(),order_.end(),0U);
    split(b,0,Id(order_.size()));
}
void Collider::refit(const Body& b) {
    if (b.faces.size()!=order_.size()) throw std::runtime_error("Collision topology changed during fitting.");
    // Children always follow their parent. Reuse the original face partition
    // as each underlying layer moves, including any static seat in the tree.
    for (auto i=nodes_.size();i-->0;) {
        auto& n=nodes_[i];
        if (n.right) {
            n.lo=glm::min(nodes_[i+1].lo,nodes_[n.right].lo);
            n.hi=glm::max(nodes_[i+1].hi,nodes_[n.right].hi);
        } else {
            n.lo=V3(1.e10f);
            n.hi=V3(-1.e10f);
            for (Id j=n.first;j<n.first+n.count;++j) for (Id v:b.faces[order_[j]]) {
                n.lo=glm::min(n.lo,b.vertices[v].p);
                n.hi=glm::max(n.hi,b.vertices[v].p);
            }
        }
    }
}
Id Collider::split(const Body& b, Id first, Id count) {
    const Id idx=Id(nodes_.size());
    V3 lo(1.e10f),hi(-1.e10f);
    for (Id i=first;i<first+count;++i) for (Id v:b.faces[order_[i]]) {
        const auto p=b.vertices[v].p;
        lo=glm::min(lo,p);
        hi=glm::max(hi,p);
    }
    nodes_.push_back({lo,hi,first,count,0});
    if (count>8) {
        const auto size=hi-lo;
        int k=size.x>size.y ? 0:1;
        if (size.z>size[k]) k=2;
        const auto center=[&](Id i){
            auto t=b.faces[i];
            return b.vertices[t[0]].p[k]+b.vertices[t[1]].p[k]+b.vertices[t[2]].p[k];
        };
        const auto start=order_.begin()+first;
        std::nth_element(start,start+count/2,start+count,[&](Id x,Id y){return center(x)<center(y);});
        split(b,first,count/2);
        const Id right=split(b,first+count/2,count-count/2);
        nodes_[idx].right=right;
    }
    return idx;
}
void Collider::query(const Body& b,V3 p, Id id, Closest& best) const {
    const auto& node=nodes_[id];
    if (node.right) {
        const auto &l=nodes_[id+1],&r=nodes_[node.right];
        const auto dl=box_distance(p,l.lo,l.hi),dr=box_distance(p,r.lo,r.hi);
        if (dl<dr) {
            if (dl<best.distance2) query(b,p,id+1,best);
            if (dr<best.distance2) query(b,p,node.right,best);
        } else {
            if (dr<best.distance2) query(b,p,node.right,best);
            if (dl<best.distance2) query(b,p,id+1,best);
        }
        return;
    }
    for (Id i=node.first;i<node.first+node.count;++i) {
        const Id face=order_[i];
        const auto t=b.faces[face];
        const auto &a=b.vertices[t[0]],&c=b.vertices[t[1]],&d=b.vertices[t[2]];
        const auto w=barycentric(p,a.p,c.p,d.p);
        const auto q=a.p*w.x+c.p*w.y+d.p*w.z;
        const auto dist=sq(q-p);
        if (dist<best.distance2) best={dist,face,q,unit(a.normal*w.x+c.normal*w.y+d.normal*w.z),w};
    }
}
Closest Collider::nearest(const Body& b,V3 p) const {
    Closest best{std::numeric_limits<float>::max()};
    query(b,p,0,best);
    return best;
}
// A folded body can have several nearby faces, including articular
// surfaces that overlap. Query each side of the gap independently.
Closest Collider::facing(const Body& b,V3 p,V3 normal,float reach) const {
    Closest best{reach*reach};
    const auto visit=[&](auto&& self,Id id)->void {
        const auto& node=nodes_[id];
        if (box_distance(p,node.lo,node.hi)>=best.distance2) return;
        if (node.right) {self(self,id+1);self(self,node.right);return;}
        for (Id k=node.first;k<node.first+node.count;++k) {
            const Id face=order_[k];
            const auto [i,j,l]=b.faces[face];
            const auto &a=b.vertices[i],&c=b.vertices[j],&d=b.vertices[l];
            if (glm::dot(normal,a.normal+c.normal+d.normal)<.8f) continue;
            const auto w=barycentric(p,a.p,c.p,d.p);
            const auto q=a.p*w.x+c.p*w.y+d.p*w.z;
            const auto dist=sq(q-p);
            if (dist>=best.distance2) continue;
            const auto axis=unit(a.normal*w.x+c.normal*w.y+d.normal*w.z);
            if (glm::dot(axis,normal)>.38f) best={dist,face,q,axis,w};
        }
    };
    if (!b.faces.empty()) visit(visit,0);
    return best;
}
void Simulation::set_body(Body b) {
    if (!b.bones || b.bones>max_skeleton_bones) throw std::runtime_error("Invalid fitting skeleton size.");
    body_=std::move(b);
    collider_.build(body_);
}

Skin Simulation::recut(const Pattern& p,const Pattern& old,const Sheet& previous,const Skin& prior,bool keep_fit) {
    if (!prior.empty() && prior.size()!=previous.points.size())
        throw std::runtime_error("The old weights do not match the cut.");
    auto next=cut(p,&body_);
    if (prior.empty() && !keep_fit) {
        initialise(p,std::move(next),false);
        return {};
    }
    // Sample the old fit and the paint at the same point in panel space.
    // Sewing and cuts can change indices and even split a painted vertex.
    Skin paint(prior.empty()?0:next.points.size());
    std::array<bool,max_panels> added{};
    Body surface;
    surface.vertices.reserve(previous.points.size());
    for (const auto& v:previous.points) surface.vertices.push_back({V3(v.local,0),{0,0,1},{}});
    Collider local;
    for (Id k=0;k<p.panels.size();++k) {
        const auto& name=p.panels[k].name;
        const auto found=std::ranges::find(old.panels,name,&Panel::name);
        Id source=Id(found-old.panels.begin());
        if (old.panels.size()==p.panels.size() && (found==old.panels.end() || old.panels[k].name==name))
            source=k;
        surface.faces.clear();
        for (auto tri:previous.faces) if (previous.points[tri[0]].panel==source) surface.faces.push_back(tri);
        if (surface.faces.empty()) {added[k]=true;continue;}
        // A hand chart projects the palm and back to the same UV region.
        // Use the 3D surface for transferred weights and keep the new trace.
        const bool traced=p.panels[k].hand!=0;
        if (traced) for (auto tri:surface.faces) for (auto i:tri) surface.vertices[i].p=previous.positions[i];
        local.build(surface);
        for (Id i=0;i<next.points.size();++i) {
            if (next.points[i].panel!=k) continue;
            const auto v=next.points[i].local;
            if (i<previous.points.size() && previous.points[i].panel==source && previous.points[i].local==v) {
                if (!paint.empty()) paint[i]=prior[i];
                if (keep_fit) next.positions[i]=previous.positions[i];
                continue;
            }
            const auto hit=local.nearest(surface,traced?next.positions[i]:V3(v,0));
            const auto [a,b,c]=surface.faces[hit.face];
            if (!paint.empty()) paint[i]=interpolate_skin(prior,surface.faces[hit.face],hit.bary);
            if (traced || !keep_fit) continue;
            const auto x=previous.positions[a],y=previous.positions[b],z=previous.positions[c];
            const auto base=x*hit.bary.x+y*hit.bary.y+z*hit.bary.z;
            auto at=base;
            if (hit.distance2>1.e-12f) {
                // Extrapolate a moved edge using its old tangent plane.
                const auto da=v-previous.points[a].local;
                const auto u=previous.points[b].local-previous.points[a].local;
                const auto w=previous.points[c].local-previous.points[a].local;
                const float det=u.x*w.y-u.y*w.x;
                if (std::abs(det)>1.e-10f) {
                    const auto target=x+(y-x)*((da.x*w.y-da.y*w.x)/det)+(z-x)*((u.x*da.y-u.y*da.x)/det);
                    at+=unit(target-base,{0,0,0})*std::sqrt(hit.distance2);
                }
            }
            next.positions[i]=at;
        }
    }
    initialise(p,std::move(next),false);
    if (!paint.empty()) {
        if (std::ranges::find(added,true)!=added.end()) {
            const auto automatic=bake(p).skin;
            for (Id i=0;i<paint.size();++i) if (added[sheet_.points[i].panel]) paint[i]=automatic[i];
        }
        for (Id i=0;i<paint.size();++i) paint[i]=paint[sheet_.points[i].weld];
    }
    return paint;
}

void Simulation::reset(const Pattern& p,const Garment* resume) {
    auto sheet=resume ? resume->sheet:cut(p,&body_);
    if (resume) {
        const float factor=body_.height/resume->pattern.height;
        for (auto& x:sheet.positions) x*=factor;
        for (auto& v:sheet.points) v.local*=factor;
    }
    initialise(p,std::move(sheet),resume!=nullptr);
}
namespace {
void check_folds(const Sheet&,const ClothShell&,FitReport&);
}
void Simulation::initialise(const Pattern& p,Sheet sheet,bool resume) {
    if (body_.faces.empty()) throw std::runtime_error("Fit a character before draping.");
    sheet_=std::move(sheet);
    steps_=0;
    speed_=0;
    drag_.clear();
    links_.clear();
    rest_frames_.clear();
    rest_frames_.reserve(sheet_.faces.size());
    patches_.clear();
    folds_.clear();
    spacing_=p.spacing;
    const Id n=Id(sheet_.points.size());
    sum_.resize(n);
    separated_=false;
    previous_depth_.resize(n);
    blocked_.resize(n);
    counts_.resize(n);
    strain_.assign(n,0);
    mass_inv_.assign(n,0);
    clearance_.resize(n);
    drop_.resize(n);
    freedom_.resize(n);
    contacts_.assign(n,{});
    outer_contacts_.assign(n,{});
    follow_.clear();
    rest_positions_.clear();
    rest_normals_.clear();
    next_.resize(n);
    cells_.resize(2*n+1);
    if (p.formed) {
        const auto& points=sheet_.points;
        // The last is the rest surface. A planar XPBD metric would flatten
        // the sole and pull opposite sides of a finger through one another.
        if (!resume) {
            // The smoothing pass may move tangentially across a knuckle.
            // Restore clearance at the closest point of the original hand.
            for (Id i=0;i<n;++i) if (p.panels[points[i].panel].hand) {
                auto& x=sheet_.positions[i];
                const auto hit=collider_.nearest(body_,x);
                const float room=glm::dot(x-hit.p,hit.n);
                if (room<.00038f) x+=hit.n*(.00038f-room);
            }
            close_seams();
        }
        for (auto t:sheet_.faces) for (Id j=0;j<3;++j) {
            const Id a=t[j],b=t[(j+1)%3];
            const float length=glm::length(sheet_.positions[a]-sheet_.positions[b]);
            if (length>1.e-6f) links_.push_back({a,b,length,0,0});
        }
        pins(p);
        const bool fresh=!resume || sheet_.gauge.empty();
        previous_=sheet_.positions;
        shell_.build(p,sheet_);
        shell_.reset_fill(sheet_);
        shell_.update(sheet_);
        // Thin only the compressed material where the outside overlaps
        // (finger webs, turned edges). Never move the underlying last.
        if (fresh) for (int pass=0;pass<6;++pass) {
            FitReport report;
            check_folds(sheet_,shell_,report);
            if (!report.shell_crossings) break;
            for (Id i:report.folds) {
                auto& gauge=sheet_.gauge[points[i].weld];
                gauge=std::max(.00005f,.65f*gauge);
            }
            for (Id i=0;i<n;++i) sheet_.gauge[i]=sheet_.gauge[points[i].weld];
            shell_.update(sheet_);
        }
        return;
    }
    std::map<std::pair<Id,Id>,Triangle> opposites;
    const auto& points=sheet_.points;
    // Transport the grain of close-fitting panels separately from their
    // positions. Distances alone cannot distinguish a flipped triangle
    // from a valid fold when the elbow or hip closes.
    std::vector<V3> guides(n);
    buckles_.assign(n,{});
    for (Id i=0;i<n;++i) {
        const auto& v=points[i];
        const auto& piece=p.panels[v.panel];
        const auto& f=piece.fabric;
        if (!piece.guides.empty()) guides[i]=piece.place(v.local);
        const float weft=f.weft<0?f.stretch:f.weft;
        // Travel limits scale with mesh resolution, the length of yarn
        // available between pins and the compliance of the cloth.
        freedom_[i]=piece.sector>0?0.f:spacing_*(2.75f+2.f*std::max(f.stretch,weft)+2.f*f.ease);
        // The preferred buckling wavelength is limited by mesh resolution.
        // No ripple is applied until the fibre actually goes into compression.
        auto& wave=buckles_[i];
        const float wavelength=std::max(5.5f*spacing_,.036f+.054f*f.bend+10.f*f.thickness);
        const float w=6.2831853f/wavelength;
        const auto uv=w*v.local;
        const auto curve=1.42f*std::sin(.39f*uv.x+.17f*uv.y);
        wave.phase={std::cos(uv.x+.90f*std::sin(.36f*uv.y+.15f*uv.x)),
                    std::cos(uv.y+curve+.86f*std::sin(.45f*uv.y-.12f*uv.x)),
                    std::cos(.66f*uv.x+.78f*uv.y+.55f*curve),
                    std::cos(-.66f*uv.x+.78f*uv.y+.55f*curve)};
        wave.amplitude=std::min(.76f*spacing_,.15f*wavelength)*
            (.12f+f.crease+.12f*f.bend)/(1+85*f.fill);
        wave.retention=f.crease;
    }
    for (auto t:sheet_.faces) {
        const auto& panel=p.panels[points[t[0]].panel];
        const auto& f=panel.fabric;
        const auto ab=points[t[1]].local-points[t[0]].local,ac=points[t[2]].local-points[t[0]].local;
        const auto allowance=V2(1+f.ease,1+f.length_ease);
        auto u0=ab*allowance,v0=ac*allowance;
        // A steam-set fold has different intrinsic lengths than its flat
        // outline. Unroll this triangle in its own plane for strain tracking.
        const bool pressed=panel.pressed && !panel.guides.empty();
        if (pressed) {
            const auto e=guides[t[1]]-guides[t[0]],d=guides[t[2]]-guides[t[0]];
            if (sq(e)>1.e-14f && sq(glm::cross(e,d))>1.e-24f) {
                const auto axis=glm::normalize(e);
                const auto along=glm::normalize(ab);
                const float side=glm::sign(ab.x*ac.y-ab.y*ac.x);
                u0=along*glm::length(e)*allowance;
                v0=(along*glm::dot(d,axis)+V2(-along.y,along.x)*side*glm::length(glm::cross(axis,d)))*allowance;
            }
        }
        const auto det=u0.x*v0.y-u0.y*v0.x;
        if (std::abs(det)<1.e-14f) throw std::runtime_error("Degenerate fabric triangle.");
        rest_frames_.push_back({V2(v0.y,-u0.y)/det,V2(-v0.x,u0.x)/det,std::abs(det)});
        const float mass=std::abs(det)*f.mass()/6.f;
        if (!panel.guides.empty()) {
            const auto normal=glm::cross(guides[t[1]]-guides[t[0]],guides[t[2]]-guides[t[0]]);
            if (sq(normal)>1.e-16f) patches_.push_back({t,unit(normal),std::abs(ab.x*ac.y-ab.y*ac.x)});
        }
        for (Id j=0;j<3;++j) {
            const Id u=t[j],v=t[(j+1)%3],w=t[(j+2)%3];
            mass_inv_[u]+=mass;
            const auto [it,first]=opposites.emplace(std::minmax(points[u].weld,points[v].weld),Triangle{u,v,w});
            // A seam shares positions, but both disjoint UV edges contribute
            // their own length, mass and fabric response.
            if (first || std::minmax(it->second[0],it->second[1])!=std::minmax(u,v)) {
                auto yarn=points[u].local-points[v].local;
                yarn.x*=1.f+f.ease;
                yarn.y*=1.f+f.length_ease;
                const float across=yarn.x*yarn.x/glm::dot(yarn,yarn);
                const float stretch=glm::mix(f.stretch,f.weft<0?f.stretch:f.weft,across);
                const float compliance=.002f+stretch*stretch*1.7f;
                float rest=glm::length(yarn);
                if (pressed && sq(guides[u]-guides[v])>1.e-14f)
                    rest*=glm::length(guides[u]-guides[v])/glm::length(points[u].local-points[v].local);
                links_.push_back({u,v,rest,compliance,0,
                    unit(guides[u]-guides[v],V3(0)),.74f*std::sqrt(compliance)});
            }
            if (first) continue;
            auto [a,b,c]=it->second;
            if (points[a].weld!=points[u].weld) std::swap(a,b);
            if (points[c].weld==points[w].weld) continue;
            const auto& other=p.panels[points[c].panel].fabric;
            const auto strength=[](const Fabric& material) {
                const float solid=material.thickness+material.lining+material.fill*(1-material.softness);
                const float bend=std::clamp(material.bend+18.f*solid,0.f,1.f);
                return std::clamp(.92f*bend*bend*std::sqrt(190.f/material.mass()),.0005f,.95f);
            };
            // Unfold each side in its own local frame before measuring the
            // rest chord. Subtracting two unrelated UV positions at a seam
            // would stretch the stitch as soon as it was sewn.
            const auto leg=[&](Id l,Id r,Id k,const Fabric& cloth) {
                const V2 allowance{1+cloth.ease,1+cloth.length_ease};
                const auto axis=glm::normalize((points[r].local-points[l].local)*allowance);
                const auto d=(points[k].local-(points[l].local+points[r].local)*.5f)*allowance;
                return V2{glm::dot(axis,d),std::abs(axis.x*d.y-axis.y*d.x)};
            };
            const auto chord=leg(u,v,w,f)-leg(a,b,c,other)*V2(1,-1);
            Hinge hinge{u,v,c,w,std::sqrt(strength(f)*strength(other)),glm::length(chord),
                        .0275f*(f.recovery+other.recovery),.5f*(f.crease+other.crease)};
            const auto& neighbor=p.panels[points[c].panel];
            if (pressed && neighbor.pressed && !neighbor.guides.empty()) {
                const auto axis=unit(guides[v]-guides[u],V3(0));
                const auto normal=[&](Id k){return unit(glm::cross(axis,guides[k]-guides[u]),V3(0));};
                const auto a0=normal(c),a1=normal(w);
                hinge.memory=glm::dot(axis,glm::cross(a1,a0));
                hinge.length=glm::length(guides[c]-guides[w]);
            }
            folds_.push_back(hinge);
        }
    }
    std::array<V2,max_panels> range{};
    for (Id k=0;k<p.panels.size();++k) {
        const auto& piece=p.panels[k];
        range[k]=V2(10,-10);
        for (auto v:piece.rings[0]) {
            const auto d=piece.fall(v);
            range[k].x=std::min(range[k].x,d);
            range[k].y=std::max(range[k].y,d);
        }
    }
    for (Id i=0;i<n;++i) {
        mass_inv_[i]=std::clamp(.10f/std::max(.001f,mass_inv_[i]),.12f,4.f);
        const auto& piece=p.panels[points[i].panel];
        const auto limits=range[points[i].panel];
        const float t=(piece.fall(points[i].local)-limits.x)/std::max(.001f,limits.y-limits.x);
        drop_[i]=std::pow(std::clamp(t,0.f,1.f),piece.sector>0?.64f:.76f);
        const auto& f=piece.fabric;
        clearance_[i]=.0035f+.5f*(f.thickness+f.lining+f.fill*(1-f.softness))+spacing_*.085f;
        // Reserve space around the crown for a short groom. This is a
        // thickness allowance, not strand collision or a bound on long hair.
        const float crown=glm::smoothstep(.911f,.959f,sheet_.positions[i].y/body_.height);
        clearance_[i]+=crown*(body_.soma?.006f:.018f);
        if (!body_.soma && sheet_.positions[i].y>body_.hips+.42f*(body_.shoulders-body_.hips))
            clearance_[i]+=std::min(.0065f,spacing_*.26f);
    }
    pins(p);
    if (!resume) {
        close_seams();
        collide(true);
        close_seams();
    }
    previous_=sheet_.positions;
    shell_.build(p,sheet_);
    shell_.reset_fill(sheet_);
    shell_.update(sheet_);
    outward_.resize(n);
    for (Id i=0;i<n;++i) outward_[i]=-shell_.normals[n+i];
    if (!patches_.empty()) {
        std::fill(sum_.begin(),sum_.end(),V3(0));
        for (const auto& patch:patches_) for (Id k:patch.face)
            sum_[points[k].weld]+=patch.normal*patch.area;
        for (Id i=0;i<n;++i) outward_[i]=unit(sum_[points[i].weld],outward_[i]);
    }
    contact_.build(sheet_,shell_);
    find_gaps(p,guides);
    measure_strain();
}
void Simulation::pins(const Pattern& p) {
    pinned_.clear();
    fixed_.clear();
    for (auto& pin:p.pins) {
        float closest=1.e10f;
        Id best=0;
        for (Id i=0;i<sheet_.points.size();++i) {
            const auto& a=sheet_.points[i];
            if (a.panel!=pin.panel) continue;
            const auto d=glm::length(a.local-pin.local);
            if (d<closest) {best=i; closest=d;}
        }
        if (closest>1.e5f) continue;
        pinned_.push_back(best);
        fixed_.push_back({best,pin.target,1});
    }
    // Long range attachment limits stop the full weight of a long panel
    // stretching its first row. Use sewn geodesic distance, never a chord
    // across a slit. One nearest anchor per particle keeps solves linear.
    const auto count=sheet_.points.size();
    tethers_.assign(count,{{},1.e10f});
    if (fixed_.empty()) return;
    using Entry=std::pair<float,Id>;
    std::priority_queue<Entry,std::vector<Entry>,std::greater<>> queue;
    std::vector<std::vector<Entry>> graph(count);
    for (auto l:links_) {
        const auto a=sheet_.points[l.a].weld, b=sheet_.points[l.b].weld;
        graph[a].emplace_back(l.rest,b);
        graph[b].emplace_back(l.rest,a);
    }
    for (auto& h:fixed_) {
        const auto root=sheet_.points[h.id].weld;
        tethers_[root]={h.target,0};
        queue.emplace(0.f,root);
    }
    while (!queue.empty()) {
        const auto [distance,i]=queue.top();
        queue.pop();
        if (distance>tethers_[i].limit) continue;
        for (const auto& [len,k]:graph[i]) if (distance+len<tethers_[k].limit) {
            tethers_[k]={tethers_[i].origin,distance+len};
            queue.emplace(distance+len,k);
        }
    }
    for (Id i=0;i<count;++i) {
        tethers_[i]=tethers_[sheet_.points[i].weld];
    }
}
void Simulation::grab(Id id,V3 target,float radius) {
    const auto& center=sheet_.points.at(id);
    if (drag_.empty()) {
        const auto a=sheet_.positions[id];
        drag_.push_back({id,a,1});
        for (Id i=0;i<sheet_.points.size();++i) {
            if (i==id || sheet_.points[i].panel!=center.panel) continue;
            const auto d=glm::length(sheet_.points[i].local-center.local);
            if (d<radius) drag_.push_back({i,sheet_.positions[i],.65f*(1-d/radius)});
        }
    }
    const auto delta=target-drag_.front().target;
    for (auto& handle:drag_) handle.target+=delta;
}
void Simulation::close_seams() {
    auto& pos=sheet_.positions;
    std::fill(sum_.begin(),sum_.end(),V3(0));
    std::fill(counts_.begin(),counts_.end(),0U);
    for (Id i=0;i<pos.size();++i) {
        const Id k=sheet_.points[i].weld;
        sum_[k]+=pos[i];
        ++counts_[k];
    }
    for (Id i=0;i<pos.size();++i) {
        const Id k=sheet_.points[i].weld;
        if (counts_[k]>1) pos[i]=sum_[k]/float(counts_[k]);
    }
}
void Simulation::collide(bool refresh,bool local) {
    auto& pos=sheet_.positions;
    for (Id i=0;i<pos.size();++i) {
        if (local && !contact_.moved(sheet_.points[i].weld)) continue;
        auto& x=pos[i];
        auto& c=contacts_[i];
        x.y=std::max(x.y,clearance_[i]);
        if (refresh) {
            // The cached tangent plane is valid only within this local patch.
            if (c.margin>0 && sq(x-c.point)<c.margin*c.margin) continue;
            const auto q=collider_.nearest(body_,x);
            const auto d=glm::dot(x-q.p,q.n);
            if (!rest_positions_.empty() && d<.017f && q.distance2<.0016f &&
                glm::dot(q.n,outward_[i])<-.48f && tethers_[i].limit>0) {
                // Hold a fold close to its own side of a closing gap. A
                // neighbour layer still needs room to pass over its lining.
                const auto own=collider_.facing(body_,x,outward_[i],.048f);
                if (glm::dot(own.n,q.n)<-.48f) {
                    const auto axis=unit(own.n-q.n);
                    const float gap=glm::dot(q.p-own.p,axis);
                    const float budget=std::min(.24f*gap,clearance_[i]+.003f);
                    const float inward=glm::dot(x-own.p,axis)-budget;
                    if (inward>0 && gap>.004f) x-=axis*std::min(inward,.4f*spacing_);
                }
            }
            if (d>clearance_[i]+.014f) c={x,{},std::sqrt(q.distance2)-clearance_[i]-.008f};
            else c={q.p,q.n,0};
        }
        if (c.margin==0) {
            const auto d=glm::dot(x-c.point,c.normal);
            if (d<clearance_[i]) x+=c.normal*(clearance_[i]-d);
        }
    }
}
void Simulation::contact_faces(bool local) {
    // Vertex contacts can miss a convex body feature under a large triangle.
    // Probe its interior near contact and share corrections across the face.
    auto& x=sheet_.positions;
    for (const auto& t:sheet_.faces) {
        const auto [a,b,c]=t;
        if (local && !contact_.moved(sheet_.points[a].weld) && !contact_.moved(sheet_.points[b].weld) &&
            !contact_.moved(sheet_.points[c].weld)) continue;
        if (contacts_[a].margin>0 && contacts_[b].margin>0 && contacts_[c].margin>0) continue;
        const auto center=(x[a]+x[b]+x[c])/3.f;
        const auto hit=collider_.nearest(body_,center);
        const auto gap=glm::dot(center-hit.p,hit.n);
        if (gap>=clearance_[a]*.85f) continue;
        const auto delta=hit.n*std::min(.005f,clearance_[a]*.85f-gap);
        for (auto j:t) if (tethers_[j].limit>0)
            x[j]+=delta*float(std::min(2U,counts_[sheet_.points[j].weld]));
    }
}
void Simulation::resolve_creases(bool local) {
    // A full offset from one thigh can be inside the other. Where two
    // opposing surfaces leave less than the requested clearance, solve both
    // planes together and use as much of the gap as actually exists.
    auto& x=sheet_.positions;
    for (Id i=0;i<x.size();++i) {
        if (local && !contact_.moved(sheet_.points[i].weld)) continue;
        const auto& c=contacts_[i];
        if (c.margin>0 || glm::dot(x[i]-c.point,c.normal)>clearance_[i]+.00001f) continue;
        const auto hit=collider_.nearest(body_,x[i]);
        const float d=glm::dot(x[i]-hit.p,hit.n);
        if (d>clearance_[i]) continue;
        const float dot=glm::dot(c.normal,hit.n);
        if (dot>-.16f) {
            if (d<=.001f) x[i]+=hit.n*(std::min(.003f,clearance_[i])-d);
            continue;
        }
        const auto across=unit(c.normal-hit.n);
        const auto mid=.5f*(c.point+hit.p);
        const float room=std::max(.0f,.5f*glm::dot(hit.p-c.point,across)-.0002f);
        const float side=glm::dot(x[i]-mid,across);
        // When shells touch in a narrow passage, preserve their order
        // using the transported cloth normal. The nearest body point can
        // switch sides even when the cloth has hardly moved.
        const float facing=glm::dot(outward_[i],across);
        const float desired=std::abs(facing)>.2f?-std::copysign(std::max(.00015f,.63f*room),facing):
            std::clamp(side,-room,room);
        x[i]+=across*(desired-side);
        shell_.limit(sheet_.points[i].weld,.6f*room);
        // Move out of a closing V instead of oscillating across its tip.
        const auto out=c.normal+hit.n;
        const auto gap=glm::dot(x[i]-hit.p,hit.n);
        if (gap<.0005f && sq(out)>1.e-6f)
            x[i]+=unit(out)*std::min(.009f,(.0005f-gap)*2/std::sqrt(sq(out)));
    }
}
void Simulation::separate() {
    // A bounded spatial hash for non-neighbour particle contact. Shared
    // seam vertices and close neighbours on one undeformed sheet are exempt.
    auto& pos=sheet_.positions;
    const auto cell=std::max(.01f,spacing_*.65f);
    const auto hash=[&](glm::ivec3 p) {
        return (Id(p.x)*73856093U ^ Id(p.y)*19349663U ^ Id(p.z)*83492791U)%Id(cells_.size());
    };
    std::fill(cells_.begin(),cells_.end(),-1);
    for (Id i=0;i<pos.size();++i) {
        const auto& a=sheet_.points[i];
        const auto c=glm::ivec3(glm::floor(pos[i]/cell));
        for (int x=-1;x<=1;++x) for (int y=-1;y<=1;++y) for (int z=-1;z<=1;++z) {
            for (int k=cells_[hash(c+glm::ivec3(x,y,z))];k>=0;k=next_[k]) {
                const auto& b=sheet_.points[k];
                auto v=pos[i]-pos[k];
                const float d2=sq(v);
                if (d2>=cell*cell || d2<1.e-14f || a.weld==b.weld ||
                    (a.panel==b.panel && glm::length(a.local-b.local)<1.6f*spacing_)) continue;
                const float limit=std::min(cell,.24f*spacing_+.5f*(clearance_[i]+clearance_[k])-.004f);
                if (d2<limit*limit) {
                    const auto offset=v*(.5f*(limit/std::sqrt(d2)-1.f));
                    pos[i]+=offset;
                    pos[k]-=offset;
                }
            }
        }
        const auto key=hash(c);
        next_[i]=cells_[key];
        cells_[key]=int(i);
    }
}
void Simulation::buckle() {
    // The inverse rest frame gives both yarns and both bias directions
    // even when triangulation chose only one of the two diagonals.
    for (Id i=0;i<buckles_.size();++i) {
        auto& b=buckles_[i];
        b.load={};b.weight={};
        sum_[i].x=b.pressure;
        b.pressure*=.93f;
    }
    const auto& x=sheet_.positions;
    for (const auto& l:links_) {
        const auto a=sheet_.points[l.a].weld,c=sheet_.points[l.b].weld;
        // Carry a fraction of a tight contact to the adjacent yarns.
        // A sharp fold then broadens instead of locking into one hinge.
        buckles_[a].pressure=std::max(buckles_[a].pressure,.67f*sum_[c].x);
        buckles_[c].pressure=std::max(buckles_[c].pressure,.67f*sum_[a].x);
    }
    using Axes=glm::vec4;
    for (Id i=0;i<sheet_.faces.size();++i) {
        const auto& frame=rest_frames_[i];
        const auto [a,b,c]=sheet_.faces[i];
        const auto lengths=[&](const std::vector<V3>& pos) {
            const auto e=pos[b]-pos[a],f=pos[c]-pos[a];
            const auto u=e*frame.weft.x+f*frame.weft.y;
            const auto v=e*frame.warp.x+f*frame.warp.y;
            return glm::sqrt(Axes(sq(u),sq(v),.5f*sq(u+v),.5f*sq(u-v)));
        };
        auto metric=lengths(x);
        if (!follow_.empty()) metric=glm::mix(metric,lengths(follow_),.61f);
        const auto surplus=glm::clamp(1.f-metric,0.f,.48f)*frame.area;
        for (Id j:{a,b,c}) {
            buckles_[j].load+=surplus;
            buckles_[j].weight+=frame.area;
        }
    }
    std::fill(sum_.begin(),sum_.end(),V3(0));
    std::fill(counts_.begin(),counts_.end(),0U);
    for (Id i=0;i<x.size();++i) {
        auto& b=buckles_[i];
        const auto compression=b.load/std::max(b.weight,1.e-14f);
        // With little compression, the amplitude of a bent yarn grows
        // with the square root of the arc length surplus. Strain far
        // beyond this range belongs to an existing macroscopic fold.
        const auto slack=glm::sqrt(glm::clamp((compression-.008f)/.102f,0.f,1.f));
        const auto thick=glm::smoothstep(.05f,.72f,b.retention);
        auto load=glm::mix(glm::smoothstep(Axes(.032f),Axes(.27f),compression),slack,thick);
        load*=1.f-.54f*glm::smoothstep(Axes(.15f),Axes(.32f),compression);
        // The bias directions let a sheared patch buckle diagonally.
        // Prefer the shortening direction instead of summing four waves.
        const auto blend=load*load*load*Axes(.68f,1.f,.93f,.93f);
        const float goal=b.amplitude*glm::dot(b.phase,blend*load)/std::max(.034f,glm::dot(blend,Axes(1)));
        const auto j=sheet_.points[i].weld;
        sum_[j].x+=goal;
        ++counts_[j];
    }
    for (Id i=0;i<x.size();++i) {
        auto& b=buckles_[i];
        const auto j=sheet_.points[i].weld;
        const auto target=sum_[j].x/float(counts_[j]);
        b.pressure=buckles_[j].pressure;
        const float rate=std::abs(target)>std::abs(b.curvature)?.24f:.19f-.172f*b.retention;
        b.curvature=glm::mix(b.curvature,target,rate);
    }
}
void Simulation::limit_stretch(int iterations,float slack,bool slide) {
    // The last contact pass can push two adjacent points onto opposite
    // slopes of a closing crease. Slide the most overstretched links along
    // those slopes, accepting only short moves that shorten the link.
    if (slide && rest_positions_.empty()) return;
    const auto slide_by=[&](V3 from,V3 amount) {
        const float range=.29f*spacing_;
        if (sq(amount)>range*range) amount=unit(amount)*range;
        if (sq(amount)<1.e-12f) return from;
        auto next=from+amount;
        const auto project=[&](const Body& b,const Collider& c) {
            const auto q=c.nearest(b,next);
            const auto d=glm::dot(next-q.p,q.n);
            if (d<.0012f && q.distance2<.0004f) next+=q.n*(.0012f-d);
        };
        if (!support_.faces.empty()) project(support_,support_collider_);
        project(body_,collider_);
        return sq(next-from)<=range*range*1.1f && glm::dot(next-from,amount)>0?next:from;
    };
    auto& pos=sheet_.positions;
    for (int sweep=0;sweep<iterations;++sweep) {
        const float progress=float(sweep)/float(iterations);
        const float tolerance=slack>0?slack+.22f*glm::smoothstep(.26f,1.f,progress)+
            .16f*glm::smoothstep(.82f,1.f,progress):0.f;
        bool adjusted=false;
        for (std::size_t j=0;j<links_.size();++j) {
            const auto& link=links_[(sweep%2) ? links_.size()-1-j : j];
            const auto a=sheet_.points[link.a].weld,b=sheet_.points[link.b].weld;
            const auto d=pos[a]-pos[b];
            const auto limit=link.rest*(1.018f+tolerance+link.allowance);
            if (sq(d)<=limit*limit) continue;
            const auto wa=tethers_[a].limit>0?mass_inv_[a]:0.f;
            const auto wb=tethers_[b].limit>0?mass_inv_[b]:0.f;
            if (wa+wb<=0) continue;
            const auto correction=d*((slack>0?1.f:.78f)*(1-limit/glm::length(d))/(wa+wb));
            if (slide) {
                const auto p=slide_by(pos[a],-wa*correction);
                const auto q=slide_by(pos[b],wb*correction);
                if (sq(p-q)>=sq(d)) continue;
                pos[a]=p;
                pos[b]=q;
            } else {
                pos[a]-=wa*correction;
                pos[b]+=wb*correction;
            }
            adjusted=true;
        }
        if (!adjusted) break;
    }
    for (Id i=0;i<pos.size();++i) pos[i]=pos[sheet_.points[i].weld];
}

void Simulation::unfold() {
    auto& x=sheet_.positions;
    for (const auto& patch:patches_) {
        const auto [i,j,k]=patch.face;
        const auto u=x[j]-x[i],v=x[k]-x[i];
        const auto n=patch.normal;
        const auto tight=std::max({buckles_[i].pressure,buckles_[j].pressure,buckles_[k].pressure});
        const float required=(.23f+.26f*tight)*patch.area-glm::dot(n,glm::cross(u,v));
        if (required<=0) continue;
        const auto b=glm::cross(v,n),c=glm::cross(n,u),a=-b-c;
        const float denom=mass_inv_[i]*sq(a)+mass_inv_[j]*sq(b)+mass_inv_[k]*sq(c);
        const float scale=.82f*required/std::max(.04f*patch.area,denom);
        x[i]+=a*(scale*mass_inv_[i]);
        x[j]+=b*(scale*mass_inv_[j]);
        x[k]+=c*(scale*mass_inv_[k]);
    }
    // Smooth curvature on the sewn sheet as a whole. Each panel has
    // separate UVs, but the seam must bend like one continuous strip.
    std::fill(sum_.begin(),sum_.end(),V3(0));
    std::fill(counts_.begin(),counts_.end(),0U);
    for (const auto& l:links_) {
        const auto a=sheet_.points[l.a].weld,b=sheet_.points[l.b].weld;
        const auto d=x[l.a]-x[l.b];
        const auto pull=d-.42f*l.grain*l.rest;
        sum_[a]-=pull;sum_[b]+=pull;
        ++counts_[a];++counts_[b];
    }
    for (Id i=0;i<x.size();++i) {
        const auto k=sheet_.points[i].weld;
        const auto& b=buckles_[i];
        if (!counts_[k]) continue;
        const V3 laplacian=sum_[k]/float(counts_[k]);
        const float relax=patches_.empty()?0.f:freedom_[i]>0?.31f-.21f*b.retention:.012f;
        x[i]+=laplacian*glm::mix(relax,.64f,b.pressure);
        // Only supply missing curvature. Do not continue accelerating an
        // existing fold or force a free edge beyond the available yarn.
        const auto n=unit(-shell_.normals[x.size()+i]+.72f*outward_[i],outward_[i]);
        const float existing=-glm::dot(laplacian,n);
        const float sign=b.curvature<0?-1.f:1.f;
        const float demand=std::max(0.f,std::abs(b.curvature)-std::max(0.f,sign*existing));
        const float limit=std::clamp(1.f-std::abs(existing)/(.55f*spacing_),0.f,1.f);
        const auto response=.21f+b.retention*(sign>0?.68f:.35f);
        x[i]+=n*(response*demand*sign*limit*(1-b.pressure));
    }
}
void Simulation::straighten() {
    // Signed dihedral angle about the shared edge. Unlike a distance-only
    // spring this also resists shallow folds on very stiff fabric.
    auto& pos=sheet_.positions;
    for (auto& h:folds_) {
        const auto axis=pos[h.b]-pos[h.a];
        const auto length2=sq(axis);
        if (length2<1.e-12f) continue;
        const auto ac=pos[h.c]-pos[h.a],ad=pos[h.d]-pos[h.a];
        const auto tc=glm::dot(ac,axis)/length2,td=glm::dot(ad,axis)/length2;
        const auto c=ac-tc*axis,d=ad-td*axis;
        const float c2=sq(c),d2=sq(d);
        if (std::min(c2,d2)<1.e-12f) continue;
        const auto unit_axis=axis/std::sqrt(length2);
        const float sine=glm::dot(unit_axis,glm::cross(d,c));
        const float cosine=-glm::dot(c,d);
        // sin(angle) suffices for small angles. Bound the correction near
        // a fully folded sheet so contact can still resolve on each sweep.
        const float angle=cosine>0 ? sine/std::sqrt(c2*d2):std::copysign(1.f,sine);
        // Relax the rest angle under sustained deformation. A hard fold
        // still opens even in cloth that retains a crease after release.
        if (h.retention>0) {
            const float goal=h.retention*std::clamp(angle,-.92f,.92f);
            h.memory=glm::mix(h.memory,goal,std::abs(goal)>std::abs(h.memory)?.008f:.0015f);
        }
        const auto gc=-glm::cross(unit_axis,c)/c2,gd=glm::cross(unit_axis,d)/d2;
        const auto gb=-tc*gc-td*gd,ga=-gb-gc-gd;
        const auto w=mass_inv_[h.a]*sq(ga)+mass_inv_[h.b]*sq(gb)+mass_inv_[h.c]*sq(gc)+mass_inv_[h.d]*sq(gd);
        const float bend=glm::clamp(.5f-cosine/std::sqrt(c2*d2),0.f,1.f);
        const float resistance=patches_.empty() || !freedom_[h.c]?h.strength:glm::mix(h.strength,.94f,bend*bend);
        const float contact=std::max(buckles_[h.a].pressure,buckles_[h.b].pressure);
        const auto scale=-glm::mix(resistance,.93f,contact)*(angle-(1-bend)*(1-contact)*h.memory)/w;
        pos[h.a]+=ga*(scale*mass_inv_[h.a]);
        pos[h.b]+=gb*(scale*mass_inv_[h.b]);
        pos[h.c]+=gc*(scale*mass_inv_[h.c]);
        pos[h.d]+=gd*(scale*mass_inv_[h.d]);
    }
}

void Simulation::step(const Pattern& p) {
    constexpr float dt=1.f/180.f;
    auto& pos=sheet_.positions;
    if (p.formed) {
        if (!drag_.empty() || !fixed_.empty()) {
            for (const auto& h:drag_) pos[h.id]=glm::mix(pos[h.id],h.target,h.weight);
            for (const auto& h:fixed_) pos[h.id]=h.target;
            close_seams();
            measure_strain();
            shell_.update(sheet_);
        }
        ++steps_;
        return;
    }
    if (self_contact) buckle();
    if (separated_) for (Id i=0;i<pos.size();++i)
        previous_depth_[i]={sheet_.gauge[i],sheet_.loft.empty()?0.f:sheet_.loft[i]};
    for (Id i=0;i<pos.size();++i) {
        const auto delta=pos[i]-previous_[i];
        const auto& c=contacts_[i];
        const auto& f=p.panels[sheet_.points[i].panel].fabric;
        const float damping=c.margin==0 && glm::dot(pos[i]-c.point,c.normal)<clearance_[i]+.0004f?
            .68f:1.f-(.006f+.086f*f.damping);
        previous_[i]=pos[i];
        pos[i]+=delta*std::min(damping,.016f/std::max(1.e-6f,glm::length(delta)));
        pos[i].y-=gravity*9.81f*dt*dt;
    }
    for (auto& link:links_) link.lambda=0;
    for (const auto& fold:folds_) {
        // Elastic rebound of the opposing fibres as a fold opens. Apply
        // once during prediction, independent of the projection pass count.
        const auto delta=previous_[fold.c]-previous_[fold.d];
        const float distance=glm::length(delta);
        if (distance<1.e-6f) continue;
        const auto spring=fold.rebound*(fold.length-distance)/distance*delta;
        pos[fold.c]+=spring;
        pos[fold.d]-=spring;
    }
    // Strain is measured again after projection. During the solve this
    // buffer holds the mobile mass of the edging, with zero weight at pins.
    if (shell_.padded()) for (Id i=0;i<pos.size();++i)
        strain_[i]=tethers_[i].limit>0?mass_inv_[i]:0.f;
    const auto apply=[&](const Handle& h){
        const auto v=h.target-pos[h.id];
        pos[h.id]+=v*std::min(h.weight,.014f/std::max(1.e-7f,glm::length(v)));
    };
    for (Id pass=0;pass<16;++pass) {
        if (pass%4==1) straighten();
        // XPBD distance constraints. Compliance is pre-scaled by the fixed
        // timestep squared. Alternate sweep order to avoid directional bias.
        for (std::size_t j=0;j<links_.size();++j) {
            auto& link=links_[(pass%2)?links_.size()-1-j:j];
            auto& a=pos[link.a]; auto& b=pos[link.b];
            const auto d=a-b;
            const float len=glm::length(d);
            if (len<1.e-8f) continue;
            const float wa=mass_inv_[link.a],wb=mass_inv_[link.b];
            const float dl=(link.rest-len-link.compliance*link.lambda)/(wa+wb+link.compliance);
            const auto corr=d*(dl/len);
            a+=wa*corr;
            b-=wb*corr;
            link.lambda+=dl;
            if (self_contact && !patches_.empty()) {
                const float deficit=.405f*link.rest-glm::dot(a-b,link.grain);
                if (deficit>0) {
                    const auto shift=link.grain*(.76f*deficit/(wa+wb));
                    a+=wa*shift;
                    b-=wb*shift;
                }
            }
        }
        if (self_contact && pass%2) unfold();
        if (shell_.padded()) {
            for (const auto& h:fixed_) pos[h.id]=h.target;
            const int sweeps=pass==15?6:1;
            for (int i=0;i<sweeps;++i) shell_.bend_edges(sheet_,strain_);
        }
        if (!fixed_.empty()) for (Id i=0;i<pos.size();++i) {
            const auto& t=tethers_[i];
            const auto v=pos[i]-t.origin;
            const float limit=t.limit*(1.012f+.11f*p.panels[sheet_.points[i].panel].fabric.stretch);
            if (sq(v)>limit*limit) pos[i]=t.origin+v*(limit/std::sqrt(sq(v)));
        }
        for (const auto& h:drag_) apply(h);
        if (pass%4==3) for (Id i=0;i<pos.size();++i) {
            const auto& piece=p.panels[sheet_.points[i].panel];
            if (piece.hoop==0) continue;
            const auto limit=glm::mix(.78f*piece.wrap,piece.hoop,drop_[i]);
            const auto r=V3(pos[i].x-piece.origin.x,0,pos[i].z-piece.origin.z);
            const float d=glm::length(r);
            if (d<limit && d>1.e-6f) pos[i]+=r*(std::min(.004f,limit-d)/d);
        }
        if (!follow_.empty() && pass%4==1) for (Id i=0;i<pos.size();++i) {
            const auto& piece=p.panels[sheet_.points[i].panel];
            if (piece.skirt_skin) continue;
            auto delta=follow_[i]-pos[i];
            // A skin target can travel through an opposing surface in a
            // deep bend. Keep tangential transport, drop inward pressure.
            const auto& contact=contacts_[i];
            if (!contact.margin) delta-=contact.normal*std::min(0.f,glm::dot(delta,contact.normal));
            const float d=glm::length(delta);
            const float anchor=glm::smoothstep(.04f,.13f,tethers_[i].limit);
            const float slack=glm::mix(.0035f,freedom_[i],anchor);
            const float hold=glm::mix(.17f,.08f,glm::smoothstep(.025f,.058f,freedom_[i]));
            if (d>slack) pos[i]+=delta*((d-slack)*glm::mix(.53f,hold,anchor)/d);
        }
        if (pass==15) {
            if (!follow_.empty()) close_seams();
            limit_stretch(3,0.f);
        }
        if (self_contact && pass==5) separate();
        close_seams();
        if (self_contact && pass%4==3) separate_folds();
        if (!support_.faces.empty()) support_contact(pass==0 || (pass==15 && steps_<8));
        collide(pass==0);
        if (pass==11 && !follow_.empty()) contact_faces();
        if (pass==15) {
            contact_faces();
            close_seams();
            // A step can switch the nearest surface at the armpit, hip or
            // back of the knee. Resolve the new normal before publishing it.
            collide(true);
            resolve_creases();
            if (!follow_.empty()) contact_faces();
        }
        close_seams();
    }
    if (self_contact) {
        // A crease pressed between opposing surfaces has two valid contacts.
        // Sample both in the transported material frame, also when the first
        // projection already moved the vertex closer to the other surface.
        const auto fit_gap=[&]() {
            for (Id i=0;i<pos.size();++i) {
                if (contacts_[i].margin>0 || sheet_.points[i].weld!=i) continue;
                const auto n=outward_[i];
                const float range=1.9f*clearance_[i];
                if (std::abs(glm::dot(n,contacts_[i].normal))<.3f) continue;
                const auto far=collider_.nearest(body_,pos[i]+n*range);
                if (glm::dot(far.n,n)>-.25f || far.distance2>range*range) continue;
                const auto near=collider_.nearest(body_,pos[i]-n*range);
                if (glm::dot(near.n,n)<.25f || glm::dot(near.n,far.n)>-.55f) continue;
                const auto axis=unit(near.n-far.n);
                const float gap=glm::dot(far.p-near.p,axis);
                if (gap>2.4f*clearance_[i] || gap<-.003f) continue;
                const float mid=.5f*glm::dot(far.p+near.p,axis);
                const float goal=mid-std::max(.00014f,.18f*gap);
                const float correction=goal-glm::dot(pos[i],axis);
                if (std::abs(correction)<range) pos[i]+=axis*correction;
                shell_.limit(i,.145f*gap);
            }
            for (Id i=0;i<pos.size();++i) pos[i]=pos[sheet_.points[i].weld];
        };
        fit_gap();
        order_surfaces();
        if (!follow_.empty()) {
            // Resolve residual extension on the welded graph after the last
            // body projection. A highly stretched row transfers tension to
            // its neighbours, so alternate the sweep direction.
            limit_stretch(64,.015f);
            separate_folds();
            if (!support_.faces.empty()) support_contact(true);
            collide(true);
            contact_faces();
            resolve_creases();
            close_seams();
            separate_folds();
            order_surfaces();
            fit_gap();
        }
        limit_stretch(15,.14f,true);
        clear_edges();
        for (int it=0;it<5;++it) {
            if (!contact_.resolve(sheet_,clearance_,spacing_,shell_,it==0)) break;
            for (Id i=0;i<pos.size();++i) if (contact_.moved(i)) buckles_[i].pressure=1;
            if (!support_.faces.empty()) support_contact(false);
            collide(true,true);
            contact_faces(true);
            resolve_creases(true);
            close_seams();
            order_surfaces();
            fit_gap();
        }
    }
    measure_strain();
    shell_.settle(sheet_,strain_);
    if (self_contact && shell_.ease_folds(sheet_,spacing_)) {
        clear_edges();
        measure_strain();
        shell_.update(sheet_);
    }
    const bool body_clear=shell_.confine(sheet_,body_,collider_);
    const bool support_clear=shell_.confine(sheet_,support_,support_collider_);
    if (self_contact) for (int pass=0;pass<5;++pass) {
        if (!contact_.resolve(sheet_,clearance_,spacing_,shell_,pass==0,ClothContact::Phase::thickness)) break;
        if (pass>=1) for (Id i=0;i<pos.size();++i)
            if (contact_.moved(i)) buckles_[i].pressure=1;
    }
    if (self_contact) preserve_contacts(body_clear && support_clear && contact_.shell_clear());
    else separated_=false;
    float energy=0;
    for (Id i=0;i<pos.size();++i) {
        if (!(sq(pos[i])<100)) throw std::runtime_error("Unstable fit. Reset and check seam directions.");
        energy+=sq(pos[i]-previous_[i]);
    }
    speed_=std::sqrt(energy/float(pos.size()))/dt;
    ++steps_;
}

// An arbitrarily small residual can put the rim through a sharp fold.
// When the preceding step was clear, reject motion only on the offending
// welded patch. Recheck its neighbours since their vertex normals changed.
void Simulation::preserve_contacts(bool exterior_clear) {
    const auto valid=separated_;
    separated_=false;
    std::fill(blocked_.begin(),blocked_.end(),std::uint8_t{});
    auto& x=sheet_.positions;
    constexpr int max_retries=10;
    for (int pass=0;pass<=max_retries;++pass) {
        bool conflict=(pass || !contact_.shell_clear()) &&
            contact_.resolve(sheet_,clearance_,spacing_,shell_,true,ClothContact::Phase::check);
        if (conflict) {
            if (!valid) return;
            for (Id i=0;i<x.size();++i) if (contact_.moved(i)) blocked_[i]=1;
        }
        // The preceding sweeps already tested the exterior and rim when
        // neither collider nor self-contact changed their geometry.
        auto faces=std::span<const Triangle>(shell_.faces);
        if (!pass && exterior_clear) faces=faces.subspan(sheet_.faces.size(),sheet_.faces.size());
        for (auto t:faces) {
            const Surface tri{shell_.positions[t[0]],shell_.positions[t[1]],shell_.positions[t[2]]};
            if (!collider_.intersects(body_,tri) && !support_collider_.intersects(support_,tri)) continue;
            if (!valid) return;
            conflict=true;
            for (Id k:t) blocked_[sheet_.points[shell_.source[k]].weld]=1;
        }
        if (!conflict) {separated_=true;break;}
        if (pass==max_retries) break;

        if (pass) for (auto t:sheet_.faces) {
            for (Id& k:t) k=sheet_.points[k].weld;
            if (blocked_[t[0]]==1 || blocked_[t[1]]==1 || blocked_[t[2]]==1)
                for (Id i:t) if (!blocked_[i]) blocked_[i]=2;
        }
        for (Id i=0;i<x.size();++i) if (blocked_[sheet_.points[i].weld]) {
            x[i]=previous_[i];
            sheet_.gauge[i]=previous_depth_[i].x;
            if (!sheet_.loft.empty()) sheet_.loft[i]=previous_depth_[i].y;
            blocked_[i]=1;
        }
        shell_.update(sheet_);
    }
    if (std::ranges::any_of(blocked_,[](auto b){return b!=0;})) measure_strain();
}

// Build an extra key between two saved drapes without replaying their
// dynamics. Linear blending transports the lining well, but the thickness
// vector can rotate into the next fold. Reconstruct it in the current frame.
void Simulation::refold(float margin,bool project_only) {
    if (motion_.empty() || !follow_.empty()) throw std::runtime_error("Select a baked pose first.");
    shell_.update(sheet_);
    contact_.build(sheet_,shell_);
    for (Id it=0;!project_only && it<6;++it) {
        if (!contact_.resolve(sheet_,clearance_,spacing_,shell_,it==0)) break;
        if (!support_.faces.empty()) support_contact(true);
        collide(true,true);
        contact_faces(true);
        resolve_creases(true);
        close_seams();
    }
    if (!project_only) clear_edges();
    measure_strain();
    if (!project_only) shell_.settle(sheet_,strain_);
    for (Id it=0;it<3 && shell_.ease_folds(sheet_,spacing_,margin);++it) {
        if (!project_only) clear_edges();
        measure_strain();
        shell_.update(sheet_);
    }
    (void)shell_.confine(sheet_,body_,collider_);
    (void)shell_.confine(sheet_,support_,support_collider_);
    for (Id pass=0;pass<12;++pass)
        if (!contact_.resolve(sheet_,clearance_,spacing_,shell_,pass==0,ClothContact::Phase::thickness)) break;
}

void Simulation::measure_strain() {
    const auto& pos=sheet_.positions;
    std::fill(strain_.begin(),strain_.end(),0.f);
    for (const auto& e:links_) {
        const float ratio=glm::length(pos[e.a]-pos[e.b])/e.rest-1.f;
        strain_[e.a]=std::max(strain_[e.a],ratio);
        strain_[e.b]=std::max(strain_[e.b],ratio);
    }
}

bool crosses_face(const Surface& a,const Surface& b) {
    // Strict segment/triangle crossing. Shared creases, duplicate UV edges
    // and coplanar contact are not penetration through a panel.
    const auto u=b[1]-b[0],v=b[2]-b[0];
    const auto n=glm::cross(u,v);
    auto x=a[2];
    float d=glm::dot(n,x-b[0]);
    for (V3 y:a) {
        const float e=glm::dot(n,y-b[0]);
        if ((d<0 && e>0) || (d>0 && e<0)) {
            const float t=d/(d-e);
            constexpr float eps=.0001f;
            if (t>eps && t<1-eps) {
                const auto p=glm::mix(x,y,t)-b[0];
                const float s=glm::dot(glm::cross(p,v),n),r=glm::dot(glm::cross(u,p),n);
                const auto area=glm::dot(n,n);
                if (s>eps*area && r>eps*area && s+r<(1-eps)*area) {
                    // A segment with an endpoint on this triangle already
                    // meets its plane there. Float cancellation on a shared
                    // edge of an almost coplanar fold can move t inside.
                    if (std::ranges::find(b,x)==b.end() && std::ranges::find(b,y)==b.end()) return true;
                }
            }
        }
        x=y;
        d=e;
    }
    return false;
}

namespace {
void check_folds(const Sheet& sheet,const ClothShell& shell,FitReport& report) {
    struct Entry { V3 low,high; Id face; };
    std::vector<Entry> boxes;
    boxes.reserve(shell.faces.size());
    const auto surface=[count=sheet.faces.size()](Id i){return i<count ? 0u : (i<2*count ? 1u : 2u);};
    const auto coords=[&](Id i) {
        const auto [a,b,c]=shell.faces[i];
        return Surface{shell.positions[a],shell.positions[b],shell.positions[c]};
    };
    for (Id i=0;i<shell.faces.size();++i) {
        const auto [a,b,c]=coords(i);
        boxes.push_back({glm::min(a,glm::min(b,c)),glm::max(a,glm::max(b,c)),i});
    }
    std::ranges::sort(boxes,{},[](const Entry& e){return e.low.y;});
    std::vector<bool> marked(sheet.points.size());
    for (std::size_t i=0;i<boxes.size();++i) {
        const auto& a=boxes[i];
        for (auto j=i+1;j<boxes.size() && boxes[j].low.y<=a.high.y;++j) {
            const auto& b=boxes[j];
            if (b.low.x>a.high.x || b.high.x<a.low.x || b.low.z>a.high.z || b.high.z<a.low.z) continue;
            const auto x=coords(a.face),y=coords(b.face);
            if (!crosses_face(x,y) && !crosses_face(y,x)) continue;
            ++report.shell_crossings;
            const auto [first,last]=std::minmax({surface(a.face),surface(b.face)});
            ++report.shell_pairs[(first==0?0:first==1?2:3)+last];
            for (auto f:{a.face,b.face}) for (Id k:shell.faces[f]) marked[shell.source[k]]=true;
        }
    }
    report.crossings=report.shell_pairs[3];
    for (Id i=0;i<marked.size();++i) if (marked[i]) report.folds.push_back(i);
}
} // namespace

bool Collider::intersects(const Body& b,const Surface& triangle) const {
    return crossing(b,triangle).has_value();
}
std::optional<Closest> Collider::crossing(const Body& b,const Surface& triangle,
                                          std::span<const std::uint8_t> skip) const {
    if (!skip.empty() && skip.size()!=b.faces.size()) throw std::runtime_error("Incorrect collision mask.");
    if (b.faces.empty() || nodes_.empty()) return {};
    const auto lo=glm::min(triangle[0],glm::min(triangle[1],triangle[2]));
    const auto hi=glm::max(triangle[0],glm::max(triangle[1],triangle[2]));
    Closest hit;
    const auto visit=[&](auto&& self,Id node)->bool {
        const auto& n=nodes_[node];
        if (glm::any(glm::lessThan(hi,n.lo)) || glm::any(glm::greaterThan(lo,n.hi))) return false;
        if (n.right) return self(self,node+1) || self(self,n.right);
        for (Id j=n.first;j<n.first+n.count;++j) {
            if (!skip.empty() && skip[order_[j]]) continue;
            const auto [i,k,l]=b.faces[order_[j]];
            const Surface face{b.vertices[i].p,b.vertices[k].p,b.vertices[l].p};
            if (!crosses_face(face,triangle) && !crosses_face(triangle,face)) continue;
            hit.face=order_[j];
            hit.p=face[0];
            hit.n=unit(glm::cross(face[1]-face[0],face[2]-face[0]));
            if (glm::dot(hit.n,b.vertices[i].normal+b.vertices[k].normal+b.vertices[l].normal)<0)
                hit.n=-hit.n;
            return true;
        }
        return false;
    };
    if (visit(visit,0)) return hit;
    return {};
}

// A convex ridge can pass between all four samples of a face. Find its
// supporting plane and slide only the corners on the wrong side of it.
// Recheck after each pass because a corner belongs to several faces.
void Simulation::clear_edges() {
    auto& x=sheet_.positions;
    const auto project=[&](Id root,const Closest& hit) {
        const auto start=x[root];
        const float d=glm::dot(hit.p-start,hit.n)+.00035f;
        if (d<=0) return false;
        const float reach=.25f*spacing_;
        auto target=start+hit.n*std::min(reach,d);
        for (int it=0;it<4;++it) {
            const auto q=collider_.nearest(body_,target);
            const float distance=glm::dot(target-q.p,q.n);
            if (distance>=.00005f) break;
            // Do not push a corner through a second collider. Slide out
            // along the first plane while retaining its normal correction.
            if (it==3) {
                const auto from=collider_.nearest(body_,start);
                if (distance<std::min(0.f,glm::dot(start-from.p,from.n))) return false;
                break;
            }
            const float dot=std::min(0.f,glm::dot(q.n,hit.n));
            const auto tangent=q.n-dot*hit.n;
            target+=tangent*((.00018f-distance)/std::max(.005f,sq(tangent)));
            const auto delta=target-start;
            if (sq(delta)>reach*reach) target=start+unit(delta)*reach;
        }
        x[root]=target;
        return true;
    };
    for (int pass=0;pass<3;++pass) {
        bool any=false;
        for (const auto& face:sheet_.faces) {
            const Id i=sheet_.points[face[0]].weld;
            const Id j=sheet_.points[face[1]].weld;
            const Id k=sheet_.points[face[2]].weld;
            const Triangle t{i,j,k};
            const auto resolve=[&](const Body& b,const Collider& c) {
                if (const auto hit=c.crossing(b,{x[i],x[j],x[k]})) {
                    const auto center=(x[i]+x[j]+x[k])/3.f;
                    if (pass && &b==&body_) {
                        // An edge squeezed into a V can oscillate between
                        // its walls even when both endpoints have clearance.
                        // Slide the triangle towards the opening, checking
                        // the entire triangle before accepting the step.
                        const auto other=c.nearest(b,center+.007f*hit->n);
                        const auto slide=hit->n+other.n;
                        if (glm::dot(hit->n,other.n)<-.35f && sq(slide)>.01f &&
                            glm::dot(center-other.p,other.n)<.009f) {
                            const auto dir=unit(slide);
                            // Eight trials cover 35% of the largest allowed grid spacing (80 mm).
                            float distance=.00045f;
                            for (int trial=0;trial<8;++trial) {
                                if (distance>=.35f*spacing_) break;
                                const auto offset=dir*distance;
                                distance*=1.7f;
                                if (c.intersects(b,{x[i]+offset,x[j]+offset,x[k]+offset})) continue;
                                for (Id index:t) x[index]+=offset;
                                any=true;
                                return;
                            }
                        }
                    }
                    auto witness=c.nearest(b,center);
                    const float depth=glm::dot(witness.p-center,witness.n);
                    if (depth>0) {
                        // A whole edge may straddle a thin collider while
                        // both endpoints are clear. Project its interior
                        // first and distribute the displacement to the face.
                        for (Id index:t) {
                            auto plane=witness;
                            plane.p=x[index]+depth*witness.n;
                            any|=project(index,plane);
                        }
                    }
                    for (Id index:t) any|=project(index,*hit);
                }
            };
            if (!support_.faces.empty() &&
                (!outer_contacts_[i].margin || !outer_contacts_[j].margin || !outer_contacts_[k].margin))
                resolve(support_,support_collider_);
            if (!contacts_[i].margin || !contacts_[j].margin || !contacts_[k].margin ||
                std::min({contacts_[i].margin,contacts_[j].margin,contacts_[k].margin})<spacing_)
                resolve(body_,collider_);
        }
        if (!any) break;
        for (Id i=0;i<x.size();++i) x[i]=x[sheet_.points[i].weld];
    }
}

FitReport Simulation::inspect() const {
    FitReport report;
    check_folds(sheet_,shell_,report);
    auto& peak=report.peak;
    for (Id k=0;k<links_.size();++k) {
        const auto& e=links_[k];
        const float length=glm::length(sheet_.positions[e.a]-sheet_.positions[e.b]);
        const float ratio=length/e.rest-1.f;
        if (ratio>peak.ratio) peak={k,e.a,e.b,sheet_.points[e.a].panel,e.rest,length,ratio,false};
    }
    if (peak.ratio>0) {
        const auto edge=[&](Id a,Id b) {
            return std::minmax({sheet_.points[a].weld,sheet_.points[b].weld});
        };
        peak.seam=std::ranges::any_of(links_,[&](const Link& e) {
            return edge(peak.a,peak.b)==edge(e.a,e.b) && std::minmax(peak.a,peak.b)!=std::minmax(e.a,e.b);
        });
    }
    if (!motion_.empty()) {
        const auto contacts=collider_.arm_contacts(body_);
        report.hand_crossings=contacts.hand;
        report.arm_crossings=contacts.arm;
    }
    const auto& x=sheet_.positions;
    const auto depth=[&](V3 p) {
        const auto q=collider_.nearest(body_,p);
        return 1000*glm::dot(q.p-p,q.n);
    };
    std::vector<bool> mark(x.size()),crossed(x.size());
    for (Id i=0;i<x.size();++i) {
        const auto mm=depth(x[i]);
        if (mm>1) {++report.vertices;mark[i]=true;}
        if (mm>report.depth_mm) {report.deepest=i;report.depth_mm=mm;}
    }
    for (auto t:sheet_.faces) {
        // A thin protrusion can pass through an edge without catching the
        // vertices or centroid. Only run this exact test on explicit checks.
        const Surface triangle{x[t[0]],x[t[1]],x[t[2]]};
        const bool body=collider_.intersects(body_,triangle);
        const bool support=support_collider_.intersects(support_,triangle);
        if (body) ++report.body_faces;
        if (support) ++report.support_faces;
        if (body || support) for (auto i:t) crossed[i]=true;
        const auto d=depth((x[t[0]]+x[t[1]]+x[t[2]])/3.f);
        if (d>1) {
            ++report.centres;
            for (auto i:t) mark[i]=true;
        }
        if (d>report.depth_mm) {report.depth_mm=d;report.deepest=t[0];}
    }
    // The lining coincides with the simulated sheet. Also test the exterior
    // and closed borders at their actual compressed, baked thickness.
    report.shell_body_faces=report.body_faces;
    report.shell_support_faces=report.support_faces;
    report.body_by_surface[1]=report.body_faces;
    report.support_by_surface[1]=report.support_faces;
    for (Id i=0;i<shell_.faces.size();++i) {
        if (i>=sheet_.faces.size() && i<2*sheet_.faces.size()) continue;
        const auto t=shell_.faces[i];
        const Surface triangle{shell_.positions[t[0]],shell_.positions[t[1]],shell_.positions[t[2]]};
        const bool body=collider_.intersects(body_,triangle);
        const bool support=support_collider_.intersects(support_,triangle);
        const Id side=i<sheet_.faces.size()?0u:2u;
        if (body) {++report.shell_body_faces;++report.body_by_surface[side];}
        if (support) {++report.shell_support_faces;++report.support_by_surface[side];}
        if (body || support) for (auto k:t) crossed[shell_.source[k]]=true;
    }
    for (Id i=0;i<x.size();++i) if (mark[i]) report.markers.push_back(i);
    for (Id i=0;i<x.size();++i) if (crossed[i]) report.intersections.push_back(i);
    if (half_seat_.y>0) for (const auto& v:shell_.positions) {
        const auto offset=v-seat_;
        if (std::abs(offset.x)>half_seat_.x || std::abs(offset.z)>half_seat_.z) continue;
        const float mm=1000.f*(offset.y-half_seat_.y);
        if (!report.seat_gap_mm || mm<*report.seat_gap_mm) report.seat_gap_mm=mm;
    }
    report.underlayers=layer_count_;
    for (Id i=0;i<layer_points_;++i) {
        const auto d=depth(support_.vertices[i].p);
        if (d>1) ++report.under_vertices;
        report.under_depth_mm=std::max(report.under_depth_mm,d);
    }
    for (Id i=0;i<layer_faces_;++i) {
        const auto [a,b,c]=support_.faces[i];
        const auto d=depth((support_.vertices[a].p+support_.vertices[b].p+support_.vertices[c].p)/3.f);
        if (d>1) ++report.under_centres;
        report.under_depth_mm=std::max(report.under_depth_mm,d);
    }
    if (!strain_.empty()) {
        auto strains=strain_;
        const auto p95=strains.begin()+strains.size()*95/100;
        std::nth_element(strains.begin(),p95,strains.end());
        report.p95_strain=*p95;
    }
    return report;
}

Garment Simulation::bake(const Pattern& p) const {
    validate(p);
    if (sheet_.points.empty()) throw std::runtime_error("Cut a pattern first.");
    Garment g{p,sheet_,{}};
    const auto n=g.sheet.points.size();
    const auto root=[&](Id i){return g.sheet.points[i].weld;};
    g.skin.resize(n);
    // Skin once in bind pose. Interpolate influences on the closest body
    // triangle, then diffuse them over the sewn surface, never across a cut.
    using Weights=std::array<float,max_skeleton_bones>;
    std::vector<Weights> weights(n),scratch(n);
    for (Id i=0;i<n;++i) {
        if (root(i)!=i) continue;
        const auto hit=collider_.nearest(body_,g.sheet.positions[i]);
        const auto& tri=body_.faces[hit.face];
        for (Id j=0;j<3;++j) {
            const auto& s=body_.vertices[tri[j]].skin;
            for (Id k=0;k<4;++k)
                if (s.joints[k]<body_.bones) weights[i].at(s.joints[k])+=s.weights[k]*hit.bary[j];
        }
        const auto& piece=p.panels[sheet_.points[i].panel];
        const auto v=g.sheet.positions[i];
        if (piece.arm && body_.bones>=30 && !piece.guides.empty()) {
            // Projecting the whole inner sleeve onto the nearest skin can
            // pick the rib cage. Blend from the armhole to the actual arm
            // along the flat grain, keeping the wrist and elbow transfer.
            const bool left=body_.left_sign*piece.arm>0;
            const Id arm=body_.soma?(left?11:17):(left?8:16);
            const float along=-sheet_.points[i].local.y;
            const float length=-piece.guides.back().y;
            const float t=along/std::max(.01f,length);
            const float across=glm::clamp(sheet_.points[i].local.x/.30f+.5f,0.f,1.f);
            const float target=glm::smoothstep(-.046f,.37f,t+.245f*across);
            const float mix=1-glm::smoothstep(.32f,.50f,t);
            for (auto& w:weights[i]) w*=1-mix;
            weights[i][arm]+=mix*target;
            weights[i][arm-1]+=mix*(1-target)*.32f;
            weights[i][body_.soma?3:4]+=mix*(1-target)*.68f;
        }
        if (piece.leg && v.y<body_.hips-.075f*body_.height) {
            // Cloth at the inseam can be closer to the opposite leg,
            // especially when both knees touch in the bind pose.
            const Id base=body_.soma?22:23;
            const Id same=body_.left_sign*piece.leg>0?base:base+4;
            const Id other=same==base?base+4:base;
            for (Id j=0;j<4;++j) {
                weights[i][same+j]+=weights[i][other+j];
                weights[i][other+j]=0;
            }
        }
        if (piece.skirt_skin && v.y<body_.hips+.06f*body_.height) {
            // A long skirt spans both legs. Far from the body, nearest
            // triangle transfer would drive the hem with hands and toes.
            const Id hip=body_.soma?0:1, left=body_.soma?22:23, right=left+4;
            const float drop=glm::smoothstep(-.06f,.035f,(body_.hips-v.y)/body_.height);
            const float side=glm::smoothstep(-.16f,.16f,body_.left_sign*v.x/body_.height);
            const float free=glm::smoothstep(.012f,.105f,std::sqrt(hit.distance2)/body_.height);
            const float influence=glm::mix(.84f,.26f,free);
            for (auto& w:weights[i]) w*=1-drop;
            weights[i][hip]+=drop*(1-influence);
            weights[i][left]+=drop*influence*side;
            weights[i][right]+=drop*influence*(1-side);
        }
    }
    std::vector<Id> degree(n);
    for (auto t:g.sheet.faces) for (Id v:t) degree[root(v)]+=2;
    const bool limbs=!p.formed && std::ranges::any_of(p.panels,[](const Panel& panel){return panel.arm || panel.leg;});
    for (Id pass=0;pass<(limbs?15U:3U);++pass) {
        for (Id i=0;i<n;++i) for (Id k=0;k<body_.bones;++k) scratch[i][k]=weights[i][k]*.55f;
        for (auto t:g.sheet.faces) for (Id j=0;j<3;++j) {
            Id a=root(t[j]), b=root(t[(j+1)%3]), c=root(t[(j+2)%3]);
            const float factor=.45f/float(degree[a]);
            for (Id k=0;k<body_.bones;++k) scratch[a][k]+=(weights[b][k]+weights[c][k])*factor;
        }
        weights.swap(scratch);
    }
    std::vector<int> sole_side(n);
    for (const auto& point:g.sheet.points) {
        const auto& panel=p.panels[point.panel];
        if (panel.sole) sole_side[point.weld]=panel.leg;
    }
    for (Id i=0;i<n;++i) {
        if (root(i)!=i) {g.skin[i]=g.skin[root(i)];continue;}
        auto& sk=g.skin[i];
        const auto& piece=p.panels[g.sheet.points[i].panel];
        const int foot=sole_side[i]?sole_side[i]:(p.formed?piece.leg:0);
        if (foot) {
            // Keep the last and its entire seam on the same foot. Blend
            // into the shin only above the ankle, across the shaft.
            const Id bone=(body_.soma?24:25)+(body_.left_sign*foot>0?0:4);
            const auto ankle=body_.joint(bone);
            const auto local=(g.sheet.positions[i]-ankle)/body_.height;
            const float radius=std::hypot(local.x,local.z);
            const float flex=std::atan2(local.y,std::max(radius,.01f));
            const float shin=sole_side[i]?0.f:std::clamp((flex+.125f)/1.34f,0.f,1.f);
            sk.joints={std::uint16_t(bone),std::uint16_t(bone-1),0,0};
            sk.weights={1-shin,shin,0,0};
            continue;
        }
        if (p.formed && p.slot==4) {
            sk.joints={6,0,0,0};
            sk.weights={1,0,0,0};
            continue;
        }
        auto& w=weights[i];
        float sum=0;
        for (Id k=0;k<4;++k) {
            auto it=std::max_element(w.begin(),w.end());
            sk.joints[k]=std::uint16_t(it-w.begin());
            sk.weights[k]=*it;
            sum+=*it;
            *it=0;
        }
        if (!(sum>0)) throw std::runtime_error("Cannot transfer skin weights.");
        for (auto& value:sk.weights) value/=sum;
    }
    return g;
}
} // namespace nane::tailoring
