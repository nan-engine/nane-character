#include "tailoring.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <map>
#include <limits>
#include <stdexcept>

namespace nane::tailoring {
V3 deform(V3 p,const CookedSkinVertex& skin,std::span<const glm::mat4> motion,float w) {
    if (motion.empty()) return p;
    V3 q{};
    for (Id k=0;k<4;++k) if (skin.weights[k]>0) {
        if (skin.joints[k]>=motion.size()) throw std::runtime_error("Invalid joint in garment.");
        q+=skin.weights[k]*V3(motion[skin.joints[k]]*glm::vec4(p,w));
    }
    return q;
}
namespace {
using Matrix=glm::mat4;
using Matrices=std::span<const Matrix>;
V3 normal(V3 v) {return glm::dot(v,v)>1.e-15f?glm::normalize(v):V3(0,1,0);}
void append_garment(Body& support,const Garment& g,float height,Matrices motion,const PoseMix& mix={}) {
    const auto& s=g.sheet;
    ClothShell shell;
    shell.build(g.pattern,s);
    apply_drapes(shell,g,mix);
    const auto first=Id(support.vertices.size());
    std::vector<V3> normals(s.points.size());
    for (Id i=0;i<s.points.size();++i) {
        const auto& f=g.pattern.panels[s.points[i].panel].fabric;
        const auto p=deform(shell.positions[i]*(height/g.pattern.height),g.skin[i],motion);
        support.vertices.push_back({p,{},g.skin[i],f.color*f.color});
    }
    for (const auto& face:s.faces) {
        const auto a=face[0]+first,b=face[1]+first,c=face[2]+first;
        support.faces.push_back({a,b,c});
        const auto p=support.vertices[a].p;
        const auto n=glm::cross(support.vertices[b].p-p,support.vertices[c].p-p);
        for (auto j:face) normals[s.points[j].weld]+=n;
    }
    if (g.pattern.formed && g.pattern.slot==4) {
        // The fabric turns back over itself at a folded band. Its lining
        // faces out there. A layer worn on top must still be pushed away
        // from the head rather than being pulled into the fold.
        V3 lo(10),hi(-10);
        for (Id i=0;i<s.points.size();++i) {
            lo=glm::min(lo,support.vertices[first+i].p);
            hi=glm::max(hi,support.vertices[first+i].p);
        }
        const auto center=(lo+hi)*.5f;
        for (Id i=0;i<s.points.size();++i) {
            auto& n=normals[s.points[i].weld];
            if (glm::dot(n,support.vertices[first+i].p-center)<0) n=-n;
        }
    }
    for (Id i=0;i<s.points.size();++i) support.vertices[first+i].normal=normal(normals[s.points[i].weld]);
}
// The support mesh is also used for rendering and pose correspondence.
// Reserve room above it for outward trim without moving that mesh or
// pushing top layers into the individual gaps between cords.
void trim_clearance(std::vector<float>& depth,const Garment& g,float height,std::size_t first) {
    if (!has_details(g.pattern)) return;
    const auto& s=g.sheet;
    ClothShell shell;
    shell.build(g.pattern,s);
    const auto trim=garment_details(g.pattern,s,shell,g.skin);
    std::vector<float> field(s.points.size());
    const float scale=height/g.pattern.height;
    for (const auto& v:trim.vertices) {
        const auto i=v.source;
        const auto d=v.p-shell.positions[i];
        auto& lift=field[s.points[i].weld];
        lift=std::max(lift,glm::dot(d,shell.normals[i])*scale);
    }
    // Spread the peak into neighbouring triangles. Limit the slope so a
    // coarse cloth triangle spanning the bow also clears the knot.
    auto next=field;
    for (int pass=0;pass<7;++pass) {
        for (auto face:s.faces) for (Id j=0;j<3;++j) {
            const auto a=s.points[face[j]].weld,b=s.points[face[(j+1)%3]].weld;
            if (field[a]<=0 && field[b]<=0) continue;
            const float drop=.11f*scale*glm::length(shell.positions[a]-shell.positions[b]);
            next[a]=std::max(next[a],field[b]-drop);
            next[b]=std::max(next[b],field[a]-drop);
        }
        field=next;
    }
    depth.resize(first+s.faces.size());
    for (std::size_t i=0;i<s.faces.size();++i) for (Id v:s.faces[i])
        depth[first+i]=std::max(depth[first+i],field[s.points[v].weld]);
}
} // namespace

void Simulation::layers(const Outfit& o,Id active_slot,Matrices motion,bool corrected) {
    support_.vertices.clear();
    support_.faces.clear();
    seat_=half_seat_=V3(0);
    layer_count_=0;
    trim_relief_.clear();
    for (const auto& g:o) if (below(g.pattern.slot,active_slot)) {
        const auto mix=corrected?drape_mix(g.drapes,body_.rig,motion):PoseMix{};
        trim_clearance(trim_relief_,g,body_.height,support_.faces.size());
        append_garment(support_,g,body_.height,motion,mix);
        ++layer_count_;
    }
    layer_points_=Id(support_.vertices.size());
    layer_faces_=Id(support_.faces.size());
    if (!support_.faces.empty()) support_collider_.build(support_);
    std::fill(outer_contacts_.begin(),outer_contacts_.end(),Contact{});
}

void Simulation::update_layer(const Simulation& layer,Id first) {
    const auto& s=layer.sheet();
    const auto& surface=layer.shell().positions;
    auto& vertices=support_.vertices;
    if (first>vertices.size() || s.points.size()>vertices.size()-first || s.positions.size()!=s.points.size())
        throw std::runtime_error("Underlying garment changed during the pose test.");
    float moved=0;
    for (Id i=0;i<s.points.size();++i) {
        auto& v=vertices[first+i];
        const auto d=v.p-surface[i];
        moved=std::max(moved,glm::dot(d,d));
        v.p=surface[i];
        v.normal={};
    }
    for (auto t:s.faces) {
        const auto a=surface[t[0]];
        const auto n=glm::cross(surface[t[1]]-a,surface[t[2]]-a);
        for (Id i:t) vertices[first+s.points[i].weld].normal+=n;
    }
    for (Id i=0;i<s.points.size();++i)
        vertices[first+i].normal=normal(vertices[first+s.points[i].weld].normal);
    support_collider_.refit(support_);
    const float displacement=std::sqrt(moved);
    for (auto& c:outer_contacts_) c.margin=std::max(0.f,c.margin-displacement);
}

void Simulation::support_contact(bool refresh) {
    // An underlying garment is an open shell. Limit attraction to the
    // local thickness band so an open hem cannot pull in a distant sleeve.
    for (Id i=0;i<sheet_.positions.size();++i) {
        auto& v=sheet_.positions[i];
        // Only the compressed shell needs to fit between a hard support
        // and the body. Reserve sliding clearance for other cloth layers.
        constexpr float seat_gap=.0006f;
        if (!support_.faces.empty()) {
            auto& c=outer_contacts_[i];
            if (refresh && (c.margin==0 || glm::length(v-c.point)>=c.margin)) {
                const auto q=support_collider_.nearest(support_,v);
                const auto distance=std::sqrt(q.distance2);
                const float trim=q.face<trim_relief_.size()?trim_relief_[q.face]:0;
                c=distance<.032f+trim?Contact{q.p,q.n,0,q.face>=layer_faces_,trim}:Contact{v,{},distance-.025f-trim};
            }
            if (c.margin==0) {
                // At coarser cuts the fabric spans the relief with a chord.
                // Keep a sampling allowance for its sag between contacts.
                const float sag=std::min(.28f*spacing_,.32f*c.relief);
                const float margin=c.rigid?seat_gap:clearance_[i]+.001f+c.relief+sag;
                const float gap=glm::dot(v-c.point,c.normal);
                if (gap<margin && gap>-.035f) v+=c.normal*(margin-gap);
            }
        }
        if (half_seat_.y>0) {
            const auto offset=v-seat_;
            const auto inside=half_seat_+V3(seat_gap)-glm::abs(offset);
            if (inside.x>0 && inside.y>0 && inside.z>0) {
                const int k=inside.x<inside.y?(inside.x<inside.z?0:2):(inside.y<inside.z?1:2);
                v[k]+=std::copysign(inside[k],offset[k]);
            }
        }
    }
    if (half_seat_.y<=0) return;
    // Three valid vertices can still cut through a convex corner. Choose
    // the nearest supporting plane that puts the entire face outside.
    auto& x=sheet_.positions;
    for (auto t:sheet_.faces) {
        const auto [a,b,c]=t;
        const auto lo=glm::min(x[a],glm::min(x[b],x[c]))-seat_;
        const auto hi=glm::max(x[a],glm::max(x[b],x[c]))-seat_;
        const auto radius=half_seat_+V3(.0015f);
        if (glm::any(glm::greaterThanEqual(lo,radius)) || glm::any(glm::lessThanEqual(hi,-radius))) continue;
        V3 axis{};
        float best=10.f;
        for (int k=0;k<3;++k) {
            const float d=std::min(radius[k]-lo[k],radius[k]+hi[k]);
            if (d<best) {best=d;axis={};axis[k]=lo[k]+hi[k]>0?1.f:-1.f;}
        }
        const auto v=(x[a]+x[b]+x[c])/3.f-seat_;
        const auto tangent=v-glm::clamp(v,-radius,radius);
        if (glm::dot(tangent,tangent)>1.e-12f) {
            const auto n=glm::normalize(tangent);
            const float plane=glm::dot(radius,glm::abs(n))+glm::dot(seat_,n);
            const float d=plane-std::min({glm::dot(x[a],n),glm::dot(x[b],n),glm::dot(x[c],n)});
            if (d<=0) continue;
            if (d<best) axis=n;
        }
        const float plane=glm::dot(radius,glm::abs(axis))+glm::dot(seat_,axis);
        for (Id j:t) x[j]+=axis*glm::clamp(plane-glm::dot(x[j],axis),0.f,.012f);
    }
}
} // namespace nane::tailoring

namespace nane::tailoring {
namespace {
using Rotation=glm::quat;
constexpr Rotation identity(1,0,0,0);
Rotation align(V3 a,V3 b) {
    const auto u=normal(a),v=normal(b);
    const auto cross=glm::cross(u,v);
    const auto dot=std::clamp(glm::dot(u,v),-1.f,1.f);
    if (dot<-.99999f) {
        const auto axis=normal(glm::cross(u,std::abs(u.z)>.9f?V3(1,0,0):V3(0,0,1)));
        return glm::angleAxis(3.14159265f,axis);
    }
    return glm::normalize(Rotation(1+dot,cross.x,cross.y,cross.z));
}

std::vector<Matrix> pose_matrices(const Body& b,Id pose,float blend) {
    if (pose>=clip_pose || !(blend>=0 && blend<=1) || b.bones!=Id(b.rig.bones.size()) ||
        b.bones<(b.soma?30U:31U) || b.bones>max_skeleton_bones)
        throw std::runtime_error("Pose tests require a compatible mannequin and blend.");
    std::vector<Rotation> rotations(b.bones,identity);
    std::vector<Matrix> matrices(b.bones,Matrix(1));
    if (pose==0 || blend==0) return matrices;
    // Aim the actual bind segments. Both A and T pose rigs use the same
    // motion goals. Parent deltas carry finger, twist and facial joints.
    for (Id i=0;i<2;++i) {
        const Id leg=(b.soma?22:23)+4*i,arm=(b.soma?11:8)+(b.soma?6:8)*i;
        const float sign=b.left_sign*(i?-1:1);
        const auto chain=[&](Id j,V3 upper,V3 lower,bool foot) {
            const auto dir=b.joint(j+1)-b.joint(j),end=b.joint(j+2)-b.joint(j+1);
            const auto first=align(dir,upper);
            const auto second=align(end,glm::conjugate(first)*lower);
            rotations[j]=first;
            rotations[j+1]=second;
            if (foot) rotations[j+2]=glm::conjugate(first*second);
        };
        if (pose==1) {
            chain(leg,{.054f*sign,-.056f,1},{.035f*sign,-1,.024f},true);
            chain(arm,{.44f*sign,-1,.19f},{-.26f*sign,-.33f,1},false);
        } else if (pose==2) {
            rotations[arm-1]=glm::angleAxis(sign*.22f,V3(0,0,1));
            const auto inv=glm::conjugate(rotations[arm-1]);
            chain(arm,inv*V3(.48f*sign,1,.10f),inv*V3(.28f*sign,1,.21f),false);
        } else if (pose==3) {
            const float forward=i?-1.f:1.f;
            chain(leg,{sign*.052f,-1,.57f*forward},{sign*.03f,-1,i?-.87f:.18f},true);
            chain(arm,{.36f*sign,-1,-.39f*forward},{.26f*sign,-1,.33f-.42f*forward},false);
        } else if (pose==4) {
            chain(leg,{.33f*sign,-.36f,1},{-.14f*sign,-1,-.42f},true);
            chain(arm,{.23f*sign,-.32f,1},{-.14f*sign,.21f,1},false);
        }
    }
    if (pose==4) rotations[b.soma?1:2]=glm::angleAxis(.30f,V3(1,0,0));
    for (Id i=0;i<b.bones;++i) {
        const auto parent=b.rig.bones[i].parent_index;
        if (parent>=int(i)) throw std::runtime_error("Invalid skeleton hierarchy.");
        const auto pivot=b.joint(i);
        const auto base=parent<0?Matrix(1):matrices[parent];
        const auto turn=glm::mat4_cast(glm::slerp(identity,rotations[i],blend));
        matrices[i]=glm::translate(base,pivot)*turn*glm::translate(Matrix(1),-pivot);
    }
    float minimum=10;
    for (auto& v:b.vertices) if (v.p.y<.185f*b.height)
        minimum=std::min(minimum,deform(v.p,v.skin,matrices).y);
    if (minimum<2) for (auto& m:matrices) m[3].y-=minimum;
    return matrices;
}

struct Seat { V3 center,half; };
Seat seat_bounds(const Body& posed,V3 pelvis) {
    const float h=posed.height/1.78f;
    // Leave space for a fold between the seat and the pelvis.
    float low=pelvis.y;
    for (const auto& v:posed.vertices) if (v.p.z<.268f*h && v.p.z>-.18f*h &&
            std::abs(v.p.x)<.256f*h && v.p.y>pelvis.y-.22f*h) low=std::min(low,v.p.y);
    const float top=std::max(.11f*h,low-.010f*h);
    return {{0,.5f*top,.044f*h},{.256f*h,.5f*top,.224f*h}};
}
void bench(Body& out,V3 center,V3 half) {
    for (Id axis=0;axis<3;++axis) for (float sign:{-1.f,1.f}) {
        V3 n{},u{},v{};
        n[axis]=sign;
        u[(axis+1)%3]=1;
        v[(axis+2)%3]=sign;
        // Keep preview depth samples at the same scale as the fabric.
        const auto first=Id(out.vertices.size());
        constexpr Id steps=22;
        for (Id y=0;y<=steps;++y) for (Id x=0;x<=steps;++x) {
            const auto at=n+u*(2.f*x/steps-1)+v*(2.f*y/steps-1);
            out.vertices.push_back({center+half*at,n,{},V3(.135f,.172f,.21f)});
            if (x==0 || y==0) continue;
            const auto j=first+y*(steps+1)+x;
            out.faces.push_back({j-steps-2,j-steps-1,j});
            out.faces.push_back({j-steps-2,j,j-1});
        }
    }
}
// Label descendants instead of relying on contiguous finger indices.
struct ArmChain {
    Id shoulder{};
    std::array<std::uint8_t,max_skeleton_bones> member{};
    ArmChain(const Body& b,Id side) {
        shoulder=(b.soma?11U:8U)+(b.soma?6U:8U)*side;
        if (b.bones>member.size() || shoulder+2>=b.bones || b.bones!=b.rig.bones.size())
            throw std::runtime_error("Missing arm joints.");
        for (Id j=shoulder;j<b.bones;++j) {
            const auto parent=b.rig.bones[j].parent_index;
            if (parent>=int(j)) throw std::runtime_error("Invalid arm hierarchy.");
            if (j==shoulder) member[j]=1;
            else if (j==shoulder+2) member[j]=2;
            else if (parent>=0) member[j]=member[parent];
        }
    }
};

void spread_arms(const Body& b,std::span<Matrix> motion,float degrees) {
    const auto joint=[&](Id i){return V3(motion[i]*glm::vec4(b.joint(i),1));};
    const std::array arms{ArmChain(b,0),ArmChain(b,1)};
    const auto side=normal(joint(arms[0].shoulder)-joint(arms[1].shoulder));
    for (Id arm=0;arm<arms.size();++arm) {
        const auto& chain=arms[arm];
        const auto pivot=joint(chain.shoulder);
        const auto dir=normal(joint(chain.shoulder+2)-pivot);
        const auto target=arm?-side:side;
        const auto axis=glm::cross(dir,target);
        if (glm::dot(axis,axis)<1.e-10f) continue;
        const float angle=std::min(glm::radians(degrees),std::acos(std::clamp(glm::dot(dir,target),-1.f,1.f)));
        const auto delta=glm::translate(glm::rotate(glm::translate(Matrix(1),pivot),angle,normal(axis)),-pivot);
        for (Id j=chain.shoulder;j<b.bones;++j) if (chain.member[j]) motion[j]=delta*motion[j];
    }
}
} // namespace

Collider::ArmContacts Collider::arm_contacts(const Body& b) const {
    // Check the input pose separately. Cloth cannot fit between a hand
    // and a thigh if the two body surfaces already pass through each other.
    const ArmChain left(b,0),right(b,1);
    std::vector<std::uint8_t> mask(b.faces.size());
    for (Id f=0;f<b.faces.size();++f) {
        bool hand=true,arm=false,all_arm=true;
        for (Id i:b.faces[f]) {
            const auto& skin=b.vertices[i].skin;
            const auto j=skin.joints[std::ranges::max_element(skin.weights)-std::begin(skin.weights)];
            const auto tag=std::max(left.member.at(j),right.member.at(j));
            hand&=tag==2;
            arm|=tag>0;
            all_arm&=tag>0;
        }
        // Skip mixed shoulder faces on both sides of the comparison.
        mask[f]=hand?3:all_arm?2:arm?1:0;
    }
    ArmContacts result;
    for (Id f=0;f<mask.size();++f) if (mask[f]>=2) {
        const auto [i,j,k]=b.faces[f];
        if (!crossing(b,{b.vertices[i].p,b.vertices[j].p,b.vertices[k].p},mask)) continue;
        if (mask[f]==3) ++result.hand;
        else ++result.arm;
    }
    return result;
}

void Simulation::pose(const Body& bind,const Garment& g,const Outfit& other,Id test,float blend,bool physical,
                      Pattern& active,Matrices clip,float spread,bool corrected) {
    if (g.pattern.formed) physical=false;
    if (!(spread>=0 && spread<=30)) throw std::runtime_error("Use 0 to 30 degrees of arm spread.");
    if (test==clip_pose) {
        if (clip.empty() || clip.size()!=bind.bones) throw std::runtime_error("Select a clip in Studio first.");
        motion_.assign(clip.begin(),clip.end());
        const Id hips=bind.soma?0:1;
        const auto origin=bind.joint(hips);
        const auto delta=origin-V3(motion_[hips]*glm::vec4(origin,1));
        for (auto& m:motion_) m[3]+=glm::vec4(delta.x,0,delta.z,0);
    } else motion_=pose_matrices(bind,test,blend);
    if (spread>0 && test!=0) spread_arms(bind,motion_,spread);
    const auto& motion=motion_;
    Body posed=bind;
    for (auto& v:posed.vertices) {
        v.p=deform(v.p,v.skin,motion);
        v.normal=normal(deform(v.normal,v.skin,motion,0));
    }
    const auto joint=[&](Id i){return V3(motion[i]*glm::vec4(bind.joint(i),1));};
    const Id hip=bind.soma?0:1,thigh=bind.soma?22:23;
    const auto pelvis=joint(hip),knee=.5f*(joint(thigh+1)+joint(thigh+5));
    posed.hips=pelvis.y;
    posed.shoulders=joint(bind.soma?11:8).y;
    set_body(std::move(posed));
    layers(other,g.pattern.slot,motion,corrected && !physical);
    const float h=bind.height/1.78f;
    const bool seated=test==1 && blend>.64f;
    if (seated) {
        const auto bounds=seat_bounds(body_,pelvis);
        seat_=bounds.center;
        half_seat_=bounds.half;
        bench(support_,seat_,half_seat_);
        support_collider_.build(support_);
    }
    active=g.pattern;
    const float ratio=bind.height/active.height;
    resize(active,bind.height);
    for (auto& pin:active.pins) {
        float nearest=10;
        Id picked=0;
        for (Id i=0;i<g.sheet.points.size();++i) {
            const auto& v=g.sheet.points[i];
            const auto d=glm::length(v.local*ratio-pin.local);
            if (v.panel==pin.panel && d<nearest) {nearest=d;picked=i;}
        }
        pin.target=deform(pin.target,g.skin.at(picked),motion);
    }
    const bool bent=test==1 || test==4;
    // Read the cut in bind space. Shifting the guides along with the hips
    // before reset would move the front rise below the crotch in a squat.
    reset(active,&g);
    for (auto& piece:active.panels) {
        piece.origin=V3(motion[hip]*glm::vec4(piece.origin,1));
        if (bent) piece.hoop*=1-blend;
    }
    const auto rest_facing=physical?outward_:std::vector<V3>{};
    if (physical) {
        follow_.resize(sheet_.points.size());
        const auto rotate=[&](Id i,V3 v){return deform(v,g.skin.at(i),motion,0);};
        // A flat or wrapped user cut has no cross-section guides. Its
        // settled bind fit supplies the material frame, even at a slit.
        const auto from_fit=[&](Id i) {
            const auto& panel=active.panels[sheet_.points[i].panel];
            return panel.guides.empty() && !panel.sector;
        };
        for (auto& l:links_) if (from_fit(l.a))
            l.grain=normal(sheet_.positions[l.a]-sheet_.positions[l.b]);
        for (auto t:sheet_.faces) if (from_fit(t[0])) {
            const auto [a,b,c]=t;
            const auto u=sheet_.positions[b]-sheet_.positions[a];
            const auto v=sheet_.positions[c]-sheet_.positions[a];
            const auto n=glm::cross(u,v);
            if (glm::dot(n,n)>1.e-16f) patches_.push_back({t,normal(n),glm::length(n)});
        }
        for (auto& gap:gaps_) {
            gap.normal=normal(rotate(gap.point,gap.normal));
            gap.origin=deform(gap.origin,g.skin[gap.point],motion);
        }
        for (Id i=0;i<outward_.size();++i) outward_[i]=normal(rotate(i,outward_[i]));
        for (auto& l:links_) if (glm::dot(l.grain,l.grain)>0)
            l.grain=normal(rotate(l.a,l.grain)+rotate(l.b,l.grain));
        for (auto& patch:patches_) {
            const auto [a,b,c]=patch.face;
            const auto n=patch.normal;
            patch.normal=normal(rotate(a,n)+rotate(b,n)+rotate(c,n));
        }
    }
    std::vector<V3> skirt;
    for (Id i=0;i<sheet_.positions.size();++i) {
        auto& p=sheet_.positions[i];
        const auto rest=p;
        const auto& piece=g.pattern.panels[sheet_.points[i].panel];
        p=deform(rest,g.skin.at(i),motion);
        if (!physical) continue;
        follow_[i]=p;
        if (piece.skirt_skin && piece.sector>0) {
            // A circular skirt has an exact distance from waist to hem
            // on each radial line. Use that length to place the cloth over
            // the lap, down the shin and then along the floor. Preserving
            // angular order avoids piling the entire hem at the same point.
            if (skirt.empty()) skirt.resize(sheet_.points.size());
            const auto& panel=active.panels[sheet_.points[i].panel];
            const auto local=sheet_.points[i].local;
            constexpr float pi=3.14159265f;
            const float k=pi/panel.sector;
            const float s=std::max(0.f,panel.fall(local));
            const float theta=k*std::atan2(local.x,k*panel.wrap-local.y);
            const float a=(panel.back?pi-theta:theta)+glm::radians(panel.yaw);
            const auto outward=normal(V3(motion[hip]*glm::vec4(std::sin(a),0,std::cos(a),0))*V3(1,0,1));
            const auto origin=panel.origin;
            const float across=glm::smoothstep(.18f,.86f,std::cos(a));
            const float knee_r=glm::length(V2(knee.x-origin.x,knee.z-origin.z))+.110f*h;
            const float dr=std::max(.06f*h,knee_r-panel.wrap);
            const float dy=std::max(.02f*h,origin.y-knee.y-.119f*h);
            const float along=std::hypot(dr,dy);
            const float top=std::min(s,along);
            const float rest_length=s-top;
            const float lap=panel.wrap+top*(dr/along)+rest_length*.23f;
            const float lap_y=origin.y-top*(dy/along)-rest_length*.973f;
            const float slope=glm::clamp(.65f/k,.22f,.48f);
            const float amount=bent?glm::smoothstep(.05f,.85f,blend):0;
            const float radial=glm::mix(.365f,slope,amount);
            const float y=glm::mix(origin.y-s*std::sqrt(1-radial*radial),lap_y,across*amount);
            const float r=glm::mix(panel.wrap+s*radial,lap,across*amount)+
                          .72f*std::max(0.f,.014f*h-y);
            const auto q=origin+outward*r;
            skirt[i]=V3(q.x,std::max(.014f*h,y),q.z);
            const float pleat=panel.gathers?.052f*h*std::cos(2.f*panel.gathers*theta):0;
            const auto start=skirt[i]+outward*(pleat*glm::smoothstep(.10f*h,.69f*h,s));
            p=glm::mix(p,start,glm::smoothstep(.015f*h,.21f*h,s));
            continue;
        }
        if (!bent || !piece.skirt_skin || rest.y>bind.hips+.183f*h) continue;
        // Start the free skirt outside the swept thighs, then let the same
        // sewn sheet settle over the lap. Pure skin inspection skips this.
        const float fall=bind.hips+.143f*h-rest.y;
        const float r=std::max(.01f*h,std::hypot(rest.x,rest.z));
        const float front=glm::smoothstep(-.25f,.64f,rest.z/r);
        const float weight=glm::smoothstep(-.04f*h,.16f*h,fall)*glm::smoothstep(.04f,.81f,blend);
        const float walk=std::max(.01f*h,knee.z-pelvis.z+.034f*h);
        const float over=std::min(fall,walk);
        const float depth=glm::mix(pelvis.z,knee.z,over/walk);
        const auto lap=V3{rest.x,pelvis.y+.137f*h+(knee.y-pelvis.y)*over/walk-std::max(0.f,fall-walk),
                          depth+.104f*h+.18f*std::max(0.f,rest.z)};
        auto rear=V3(motion[hip]*glm::vec4(rest,1));
        if (seated && rear.y<seat_.y+half_seat_.y+.02f*h) {
            const auto extent=glm::abs(rear-seat_)/half_seat_;
            if (extent.x<1.08f && extent.z<1.08f) {
                if (extent.x>extent.z) rear.x=std::copysign(1.08f*half_seat_.x,rear.x);
                else rear.z=seat_.z-1.08f*half_seat_.z;
            }
        }
        const auto floor=std::max(.005f*h,.004f*h-rear.y);
        if (rear.y<.004f*h) rear+=V3(rest.x/r,1,rest.z/r)*floor;
        p=glm::mix(p,glm::mix(rear,lap,front),weight);
    }
    if (!skirt.empty()) {
        const auto sector=[&](Id i) {
            const auto& piece=active.panels[sheet_.points[i].panel];
            return piece.skirt_skin && piece.sector>0;
        };
        for (auto& l:links_) if (sector(l.a)) l.grain=normal(skirt[l.a]-skirt[l.b]);
        for (auto t:sheet_.faces) if (sector(t[0])) {
            const auto [a,b,c]=t;
            const auto u=sheet_.points[b].local-sheet_.points[a].local;
            const auto v=sheet_.points[c].local-sheet_.points[a].local;
            patches_.push_back({t,normal(glm::cross(skirt[b]-skirt[a],skirt[c]-skirt[a])),std::abs(u.x*v.y-u.y*v.x)});
        }
    }
    close_seams();
    if (physical) {
        closing_folds(g.sheet.positions,rest_facing);
        // Skinning can collapse a row of triangles to a line or put two
        // rows through one another before the first physical step. Transport
        // the tangent vectors rather than copying this local scale change.
        // A soft positional term keeps this reconstruction near the pose.
        const auto original=sheet_.positions;
        const auto& vertices=sheet_.points;
        auto& x=sheet_.positions;
        for (int pass=0;pass<28;++pass) {
            std::fill(sum_.begin(),sum_.end(),V3(0));
            std::fill(counts_.begin(),counts_.end(),0U);
            for (const auto& edge:links_) {
                if (glm::dot(edge.grain,edge.grain)<.5f) continue;
                const auto a=vertices[edge.a].weld,b=vertices[edge.b].weld;
                sum_[a]+=x[b]+edge.grain*edge.rest;
                sum_[b]+=x[a]-edge.grain*edge.rest;
                ++counts_[a];++counts_[b];
            }
            for (Id i=0;i<x.size();++i) {
                const auto k=vertices[i].weld;
                if (k!=i) {x[i]=x[k];continue;}
                if (!counts_[i] || !freedom_[i]) continue;
                auto target=sum_[i]/float(counts_[i]);
                const float pin=glm::smoothstep(0.f,.09f,tethers_[i].limit);
                const auto diff=target-original[i];
                target=original[i]+diff*(pin*std::min(.985f,freedom_[i]/std::max(1.e-6f,glm::length(diff))));
                x[i]=glm::mix(x[i],target,.87f);
            }
            if (pass%7==6) {
                separate_folds();
                collide(true);
                resolve_creases();
                close_seams();
                order_surfaces();
            }
        }
        shell_.update(sheet_);
        contact_.build(sheet_,shell_);
    } else {
        // Show the same baked vertex transforms as the game, including
        // the expanded lining and rims when weights rotate at a fold.
        const bool shaped=corrected && !g.drapes.empty();
        if (shaped) {
            const auto mix=drape_mix(g.drapes,bind.rig,motion);
            apply_drapes(shell_,g,mix);
            float total=0;
            for (float weight:mix) total+=weight;
            // Sum non-negative contributions. Subtracting the bind loft
            // repeatedly can turn fully compressed padding slightly negative.
            const float rest=std::max(0.f,1.f-total);
            for (Id i=0;i<sheet_.points.size();++i) {
                sheet_.gauge[i]*=rest;
                if (!sheet_.loft.empty()) sheet_.loft[i]*=rest;
                for (Id k=0;k<g.drapes.size();++k) if (mix[k]>0) {
                    const auto& point=g.drapes[k]->points.at(i);
                    sheet_.gauge[i]+=mix[k]*point.gauge;
                    if (!sheet_.loft.empty()) sheet_.loft[i]+=mix[k]*point.loft;
                }
            }
        }
        for (Id i=0;i<shell_.positions.size();++i) {
            const auto& w=g.skin[shell_.source[i]];
            if (!shaped) {
                shell_.positions[i]=deform(shell_.positions[i],w,motion);
                shell_.normals[i]=normal(deform(shell_.normals[i],w,motion,0));
                continue;
            }
            Matrix skinning(0);
            for (Id j=0;j<4;++j) if (w.weights[j]>0) skinning+=w.weights[j]*motion.at(w.joints[j]);
            shell_.positions[i]=V3(skinning*glm::vec4(shell_.positions[i],1));
            const glm::mat3 linear(skinning);
            const auto normals=std::abs(glm::determinant(linear))>1.e-8f?glm::transpose(glm::inverse(linear)):linear;
            shell_.normals[i]=normal(normals*shell_.normals[i]);
        }
        if (shaped) for (Id i=0;i<sheet_.positions.size();++i)
            sheet_.positions[i]=shell_.positions[sheet_.positions.size()+i];
    }
    previous_=sheet_.positions;
    measure_strain();
}
} // namespace nane::tailoring

namespace nane::tailoring {
namespace {
constexpr std::uint8_t reason(WeightLimit limit) { return std::uint8_t(1U<<unsigned(limit)); }
Id influences(const CookedSkinVertex& skin) {
    return Id(std::ranges::count_if(skin.weights,[](float w){return w>0;}));
}
// Only fill unused lanes. A new influence must be both a direct relative
// in the rig and a neighbour on the stitched sheet. A child on a different
// branch (for example the other thigh) cannot cross a folded contact.
void extend_skin(const Sheet& rest,const Body& body,const Skin& original,Skin& output,std::span<Id> lanes) {
    std::vector<std::vector<Id>> neighbours(rest.points.size());
    for (auto t:rest.faces) {
        for (Id& k:t) k=rest.points[k].weld;
        for (Id j=0;j<3;++j) neighbours[t[j]].push_back(t[(j+1)%3]);
    }
    std::array<float,max_skeleton_bones> votes{};
    for (Id i=0;i<rest.points.size();++i) {
        if (rest.points[i].weld!=i || influences(original[i])==4) continue;
        auto& skin=output[i];
        votes.fill(0);
        for (Id j:neighbours[i]) for (Id k=0;k<4;++k) {
            const auto joint=original[j].joints[k];
            const float w=original[j].weights[k];
            if (w<=.001f || joint>=body.bones || influence(original[i],joint)>0) continue;
            for (Id l=0;l<4;++l) {
                if (original[i].weights[l]<=.01f) continue;
                const auto base=original[i].joints[l];
                if (body.rig.bones[base].parent_index==joint || body.rig.bones[joint].parent_index==base) {
                    votes[joint]+=w;
                    break;
                }
            }
        }
        // Avoid reaching across the midline from a central parent, even
        // where both legs or sleeves meet in a single Y-shaped seam.
        Id k=0;
        const float centre=body.joint(body.soma?0:1).x;
        while (k<4) {
            if (skin.weights[k]>0) {++k;continue;}
            const auto best=std::ranges::max_element(votes);
            if (*best<.025f) break;
            const auto j=Id(best-votes.begin());
            *best=0;
            const float side=body.joint(j).x-centre;
            if (std::abs(side)>.022f*body.height && (rest.positions[i].x-centre)*side<=0) continue;
            skin.joints[k]=std::uint16_t(j);
            lanes[i]|=1u<<k;
            ++k;
        }
    }
}
// Validate the actual linear skinning of both sides and the rim. A vertex
// test alone misses edges that cut through a fold as two joints rotate.
struct WeightPose {
    std::vector<Matrix> motion;
    Body body,support,mesh;
    Collider collider,obstacles,cloth;
    std::vector<V3> base,delta,reference;
    std::vector<float> limit;
    std::vector<std::uint8_t> mask;
    std::vector<Id> ignored,new_contacts;

    float inside(V3 x) const {
        const auto q=collider.nearest(body,x);
        return glm::dot(q.p-x,q.n);
    }

    void prepare(const Simulation& fit,const Skin& original,V3 seat,V3 half) {
        support=fit.support();
        for (auto& v:support.vertices) v.p=deform(v.p,v.skin,motion);
        if (half.y>0) bench(support,seat,half);
        if (!support.faces.empty()) obstacles.build(support);
        const auto& shell=fit.shell();
        mesh.faces=shell.faces;
        mesh.vertices.resize(shell.positions.size());
        reference.resize(mesh.vertices.size());
        for (Id i=0;i<reference.size();++i) {
            reference[i]=deform(shell.positions[i],original[shell.source[i]],motion);
            mesh.vertices[i].p=reference[i];
        }
        cloth.build(mesh);
        mask.resize(mesh.faces.size());
    }

    void check(const Simulation& fit,const Skin& proposed,std::span<std::uint8_t> blocked) {
        const auto& shell=fit.shell();
        const auto& rest=fit.sheet();
        const auto root=[&](Id k){return rest.points[shell.source[k]].weld;};
        for (Id i=0;i<mesh.vertices.size();++i)
            mesh.vertices[i].p=deform(shell.positions[i],proposed[shell.source[i]],motion);
        cloth.refit(mesh);
        const auto before=[&](Id f) {
            const auto [a,b,c]=mesh.faces[f];
            return Surface{reference[a],reference[b],reference[c]};
        };
        const auto reject=[&](Id f,WeightLimit why=WeightLimit::body) {
            for (auto k:mesh.faces[f]) blocked[root(k)]|=reason(why);
        };
        const auto restrict_pair=[&](Id f,Id j) {
            // A pair often crosses because of one corner. Test its return
            // in both faces before backing off all six influences.
            const auto reset=[&](Id face,Id point) {
                Surface tri{};
                for (Id n=0;n<3;++n) {
                    const auto k=mesh.faces[face][n];
                    tri[n]=root(k)==point?reference[k]:mesh.vertices[k].p;
                }
                return tri;
            };
            Id choice=UINT32_MAX;
            float cost=std::numeric_limits<float>::max();
            for (Id face:{f,j}) for (Id k:mesh.faces[face]) {
                const auto move=mesh.vertices[k].p-reference[k];
                const auto point=root(k);
                const float value=glm::dot(move,move);
                if (value==0 || value>=cost) continue;
                const auto left=reset(f,point),right=reset(j,point);
                if (crosses_face(left,right) || crosses_face(right,left)) continue;
                if (blocked[point]) return;
                choice=point;
                cost=value;
            }
            if (choice!=UINT32_MAX) blocked[choice]|=reason(WeightLimit::fold);
            else {reject(f,WeightLimit::fold);reject(j,WeightLimit::fold);}
        };
        const auto deeper=[&](V3 from,V3 to) {
            const float depth=inside(to);
            return depth>.0006f && depth>inside(from)+.000001f;
        };
        for (Id i=0;i<rest.points.size();++i) {
            const auto k=i+rest.points.size();
            const auto p=mesh.vertices[k].p;
            if (p!=reference[k] && deeper(reference[k],p)) blocked[rest.points[i].weld]|=reason(WeightLimit::body);
        }
        Id cleared=0;
        new_contacts.clear();
        for (Id f=0;f<mesh.faces.size();++f) {
            const auto [a,b,c]=mesh.faces[f];
            const Surface t{mesh.vertices[a].p,mesh.vertices[b].p,mesh.vertices[c].p};
            const auto old=before(f);
            if (old==t) continue;
            if (f>=rest.faces.size() && f<2*rest.faces.size() &&
                deeper((old[0]+old[1]+old[2])/3.f,(t[0]+t[1]+t[2])/3.f)) reject(f);
            // A buried patch must pass through the boundary on its way
            // out. Only let the contact contour move across faces that
            // were already under the skin, and never increase its size.
            const bool was=collider.intersects(body,old);
            const bool now=collider.intersects(body,t);
            if (was && !now) ++cleared;
            if (now && !was) {
                if (inside(old[0])>0 || inside(old[1])>0 || inside(old[2])>0)
                    new_contacts.push_back(f);
                else reject(f);
            }
            if (obstacles.intersects(support,t) && !obstacles.intersects(support,old)) reject(f,WeightLimit::support);

            // Ignore the source face and existing pairs only. A triangle
            // already in a fold can still acquire a second intersection.
            mask[f]=1;
            while (const auto hit=cloth.crossing(mesh,t,mask)) {
                const auto j=hit->face;
                const auto other=before(j);
                if (!crosses_face(old,other) && !crosses_face(other,old)) {
                    restrict_pair(f,j);
                    break;
                }
                mask[j]=1;
                ignored.push_back(j);
            }
            mask[f]=0;
            for (Id j:ignored) mask[j]=0;
            ignored.clear();
        }
        if (new_contacts.size()>cleared) {
            const auto depth=[&](Id f) {
                const auto [a,b,c]=before(f);
                return std::max({inside(a),inside(b),inside(c)});
            };
            std::ranges::sort(new_contacts,[&](Id a,Id b){return depth(a)>depth(b);});
            for (Id i=cleared;i<new_contacts.size();++i) reject(new_contacts[i]);
        }
    }
};
} // namespace

Skin Simulation::learn(const Simulation& fitting,const Skin& original,float strength,
                       WeightReport* report,const Drapes& examples) const {
    const auto& bind=fitting.body();
    const auto& rest=fitting.sheet();
    const auto size=rest.points.size();
    if (motion_.empty() || !steps_ || follow_.empty() || original.size()!=size || size!=sheet_.points.size() ||
        !(strength>=0 && strength<=1)) throw std::runtime_error("Settle the garment in a test pose before fitting weights.");
    Skin output=original;
    if (report) {
        *report={};
        report->points=Id(size);
        for (const auto& v:original) {
            report->single+=influences(v)==1;
            report->near_rigid+=std::ranges::count_if(v.weights,[](float w){return w>.0001f;})==1;
        }
    }
    if (strength==0) return output;
    std::vector<std::uint8_t> reduced(size);
    // Include other poses in the objective before applying contact limits.
    // Each contact plane and the motion penalty contribute a 4x4 quadratic
    // at a root. Repeated sweeps only need the small accumulated matrices.
    struct Objective {
        std::array<float,4> linear{};
        std::array<std::array<float,4>,4> matrix{};
    };
    std::vector<Objective> goals(size);
    std::vector<Id> lanes(size);
    extend_skin(rest,bind,original,output,lanes);
    std::vector<WeightPose> guards;
    if (examples.size()>max_drapes) throw std::runtime_error("Too many weight fitting examples.");
    guards.reserve(clip_pose+examples.size());
    std::vector<float> factor(size,1);
    for (Id test=1;test<=clip_pose+examples.size();++test) {
        const auto m=test>clip_pose?examples[test-clip_pose-1]->motion:
            test==clip_pose?motion_:pose_matrices(bind,test,1.f);
        if (m.size()!=bind.bones) throw std::runtime_error("A captured drape uses a different skeleton.");
        if ((test!=clip_pose && m==motion_) || std::ranges::any_of(guards,[&](const auto& g){return m==g.motion;}))
            continue;
        auto& g=guards.emplace_back();
        g.body=bind;
        for (auto& v:g.body.vertices) {
            v.p=deform(v.p,v.skin,m);
            v.normal=normal(deform(v.normal,v.skin,m,0));
        }
        g.collider.build(g.body);
        g.motion=m;
        Seat seat{seat_,half_seat_};
        if (test==1) {
            const Id hip=bind.soma?0:1;
            seat=seat_bounds(g.body,V3(m[hip]*glm::vec4(bind.joint(hip),1)));
        } else if (test!=clip_pose) seat={};
        g.prepare(fitting,original,seat.center,seat.half);
        g.base.resize(size);
        g.delta.resize(size);
        if (test==clip_pose) continue;
        const auto example=std::ranges::find_if(examples,[&](const auto& e){return e->motion==m;});
        const float match=example==examples.end()?0.f:1.f/std::sqrt(float(examples.size()));
        if (match && report) ++report->examples;
        for (Id i=0;i<size;++i) if (rest.points[i].weld==i) {
            const auto x=deform(rest.positions[i],original[i],m);
            const auto q=g.collider.nearest(g.body,x);
            const auto d=glm::dot(q.p-x,q.n);
            const float contact=glm::smoothstep(-.005f,.001f,d)*12.f;
            const auto goal_delta=match?(*example)->points.at(i).position-x:V3(0);
            auto& goal=goals[i];
            std::array<V3,4> move{};
            for (Id j=0;j<4;++j)
                move[j]=V3(m[output[i].joints[j]]*glm::vec4(rest.positions[i],1))-x;
            for (Id j=0;j<4;++j) {
                const float along=glm::dot(move[j],q.n);
                goal.linear[j]+=contact*along*std::max(0.f,d+.0015f)+match*glm::dot(move[j],goal_delta);
                for (Id k=0;k<4;++k)
                    goal.matrix[j][k]+=(.12f+match)*glm::dot(move[j],move[k])+contact*along*glm::dot(move[k],q.n);
            }
        }
    }
    if (report) report->poses=Id(guards.size());
    // Smooth displacements across the sewn graph. Averaging bone indices or
    // independent weight deltas would mix unrelated axes on opposite limbs.
    struct Sample {
        std::array<V3,4> joint{};
        V3 offset{},normal{},target{},sum{};
        float depth{};
        Id neighbours{};
    };
    std::vector<Sample> rows(size);
    for (Id i=0;i<size;++i) if (i==rest.points[i].weld) {
        auto& row=rows[i];
        // Contact preconditioning may already have corrected the follow
        // field. Fit the actual exported skin, including the original offset.
        const auto point=deform(rest.positions[i],original[i],motion_);
        const auto nearest=collider_.nearest(body_,point);
        row.normal=nearest.n;
        row.depth=glm::dot(nearest.p-point,nearest.n);
        const auto delta=sheet_.positions[i]-point;
        const float radius=std::max(.038f,row.depth+.006f);
        row.target=delta*std::min(1.f,radius/std::max(.0001f,glm::length(delta)));
        for (Id k=0;k<4;++k)
            row.joint[k]=V3(motion_.at(output[i].joints[k])*glm::vec4(rest.positions[i],1));
    }
    for (const auto& t:rest.faces) for (Id k:t) rows[rest.points[k].weld].neighbours+=2;
    for (Id sweep=0;sweep<12;++sweep) {
        for (auto& row:rows) row.sum={};
        for (auto t:rest.faces) {
            for (Id& k:t) k=rest.points[k].weld;
            for (Id j=0;j<3;++j)
                rows[t[j]].sum+=rows[t[(j+1)%3]].offset+rows[t[(j+2)%3]].offset;
        }
        for (Id i=0;i<size;++i) {
            auto& row=rows[i];
            if (!row.neighbours) continue;
            const float contact=glm::smoothstep(-.005f,.002f,row.depth);
            const float fidelity=glm::mix(.14f,1.f,glm::smoothstep(-.08f,-.01f,row.depth));
            constexpr float prior=.009f,smooth=4.f;
            const auto mean=row.sum/float(row.neighbours);
            const auto target=row.target*fidelity+mean*smooth;
            const float push=std::max(row.depth+.003f,glm::dot(row.target,row.normal));
            // Transfer between two influences at a time. The sum stays
            // one and neither bone can acquire a negative weight.
            const auto& before=original[i];
            auto& skin=output[i];
            for (Id a=0;a<4;++a) for (Id b=a+1;b<4;++b) {
                if ((!before.weights[a] && !(lanes[i]&(1U<<a))) ||
                    (!before.weights[b] && !(lanes[i]&(1U<<b)))) continue;
                const auto delta=row.joint[a]-row.joint[b];
                const float along=glm::dot(delta,row.normal);
                const float bias=36*contact*along;
                const auto& goal=goals[i];
                const auto& A=goal.matrix;
                const float curvature=(fidelity+smooth)*glm::dot(delta,delta)+bias*along+
                    A[a][a]+A[b][b]-2*A[a][b];
                if (curvature<1.e-9f) continue;
                const auto residual=target-(fidelity+smooth)*row.offset;
                float slope=glm::dot(residual,delta)+bias*(push-glm::dot(row.offset,row.normal))+
                    goal.linear[a]-goal.linear[b];
                for (Id j=0;j<4;++j) slope-=(A[a][j]-A[b][j])*(skin.weights[j]-before.weights[j]);
                auto& u=skin.weights[a];
                auto& v=skin.weights[b];
                const float penalty=(u-before.weights[a])-(v-before.weights[b]);
                const float step=std::clamp((slope-prior*penalty)/(curvature+2*prior),
                    std::min(0.f,std::max(-u,std::max(before.weights[a]-u-.14f,v-before.weights[b]-.14f))),
                    std::max(0.f,std::min(v,std::min(before.weights[a]-u+.14f,v-before.weights[b]+.14f))));
                u+=step;v-=step;
                row.offset+=step*delta;
            }
        }
    }
    for (Id i=0;i<size;++i) {
        const auto root=rest.points[i].weld;
        if (i!=root) {output[i]=output[root];continue;}
        const auto delta=sheet_.positions[i]-deform(rest.positions[i],original[i],motion_);
        const auto& row=rows[i];
        float f=strength;
        while (f>.005f && glm::length(delta-f*row.offset)>glm::length(delta)+.000001f) f*=.5f;
        if (f<=.005f || glm::dot(row.offset,row.offset)<1.e-12f) {
            if (glm::dot(delta,delta)>1.e-12f)
                reduced[i]|=reason(influences(original[i])==1 && !lanes[i]?WeightLimit::single:WeightLimit::residual);
            output[i]=original[i];
        } else for (Id j=0;j<4;++j) {
            output[i].weights[j]=glm::mix(original[i].weights[j],output[i].weights[j],f);
            if (output[i].weights[j]==0) output[i].joints[j]=original[i].joints[j];
        }
    }
    // Guard the change against the other test poses as well. Damp edits on
    // the welded graph if they overstretch an edge, expose a new contact
    // or deepen an existing one. A folded skirt cannot be reproduced
    // exactly by linear skinning, particularly on the far side of a joint.
    for (auto& g:guards) {
        const auto& m=g.motion;
        for (Id i=0;i<size;++i) {
            const auto root=rest.points[i].weld;
            const auto x=g.base[i]=deform(rest.positions[i],original[i],m);
            const auto d=g.delta[i]=deform(rest.positions[i],output[i],m)-x;
            const float length=glm::length(d);
            if (root!=i || length<1.e-6f) continue;
            const float depth=g.inside(x);
            float& f=factor[i];
            if (length*f>.019f) reduced[i]|=reason(WeightLimit::strain);
            f=std::min(f,.019f/length);
            if (depth+length*f<0) continue;
            while (f>.005f && g.inside(x+f*d)>std::max(.0006f,depth-.00001f)) {
                f*=.5f;
                reduced[i]|=reason(WeightLimit::body);
            }
            if (f<=.005f) f=0;
        }
        g.limit.resize(rest.faces.size());
        for (Id k=0;k<rest.faces.size();++k) {
            const auto [a,b,c]=rest.faces[k];
            const float depth=g.inside((g.base[a]+g.base[b]+g.base[c])/3.f);
            g.limit[k]=depth;
        }
    }
    std::vector<float> reduce(size);
    for (Id pass=0;pass<10;++pass) {
        std::fill(reduce.begin(),reduce.end(),1.f);
        bool changed=false;
        for (const auto& g:guards) {
            const auto move=[&](Id j){return g.delta[j]*factor[rest.points[j].weld];};
            const auto restrict=[&](Id j,float f,WeightLimit why){
                const auto i=rest.points[j].weld;
                if (factor[i]<=0) return;
                reduced[i]|=reason(why);
                reduce[i]=std::min(reduce[i],f);
                changed=true;
            };
            for (Id k=0;k<rest.faces.size();++k) {
                const auto t=rest.faces[k];
                const auto [a,b,c]=t;
                const auto delta=(move(a)+move(b)+move(c))/3.f;
                const float d=glm::length(delta);
                const float depth=g.limit[k];
                if (d>.00001f && depth+d>0 && g.inside((g.base[a]+g.base[b]+g.base[c])/3.f+delta)>
                    std::max(.0006f,depth-.00001f)) for (Id i:t) restrict(i,.5f,WeightLimit::body);
                for (Id j=0;j<3;++j) {
                    const Id u=t[j],v=t[(j+1)%3];
                    const auto diff=move(u)-move(v);
                    const float length=glm::length(rest.points[u].local-rest.points[v].local);
                    const float limit=std::max(.0015f,length*.17f);
                    const auto edge=g.base[u]-g.base[v];
                    if (glm::length(diff)>limit && glm::length(edge+diff)>glm::length(edge)+limit) {
                        const float f=limit/glm::length(diff);
                        restrict(u,f,WeightLimit::strain);restrict(v,f,WeightLimit::strain);
                    }
                }
            }
        }
        if (!changed) break;
        for (Id i=0;i<size;++i) {
            factor[i]*=reduce[i];
            if (factor[i]<.005f) factor[i]=0;
        }
    }
    // Reducing one sample can expose a crossing on a neighbouring triangle.
    // Retry locally, then discard only those welded edits. Fall back to the
    // original weights if the remaining changes cannot be certified.
    const auto finish=[&](const Skin& result,bool certified) {
        if (!report) return;
        for (Id i=0;i<size;++i) {
            const auto root=rest.points[i].weld;
            const auto reason_mask=certified?reduced[root]:reason(WeightLimit::uncertified);
            if (original[i]!=result[i]) {
                ++report->changed;
                if (reason_mask) ++report->limited;
                for (Id j=0;j<4;++j) if (result[i].weights[j]>0 && !original[i].weights[j]) {
                    ++report->expanded;break;
                }
            } else if (reason_mask) {
                ++report->rejected;
                for (Id j=0;j<report->reasons.size();++j)
                    if (reason_mask&(1U<<j)) ++report->reasons[j];
            }
        }
    };
    Skin proposed=original;
    std::vector<std::uint8_t> blocked(size);
    auto adjacent=blocked;
    for (Id pass=0;pass<12;++pass) {
        for (Id i=0;i<size;++i) {
            const auto root=rest.points[i].weld;
            if (root!=i) {proposed[i]=proposed[root];continue;}
            if (!factor[i]) {proposed[i]=original[i];continue;}
            proposed[i].joints=output[i].joints;
            for (Id k=0;k<4;++k)
                proposed[i].weights[k]=glm::mix(original[i].weights[k],output[i].weights[k],factor[i]);
        }
        std::fill(blocked.begin(),blocked.end(),std::uint8_t{});
        for (auto& g:guards) g.check(fitting,proposed,blocked);
        if (pass>=4) {
            // Reverting just one point may push a crossing one triangle
            // farther along a seam. Withdraw a small welded neighbourhood,
            // then certify every pose again before accepting the rest.
            const Id rings=1u<<(std::min(3u,(pass-4)/2));
            for (Id r=0;r<rings;++r) {
                adjacent=blocked;
                for (const auto& t:rest.faces) {
                    std::uint8_t mask=0;
                    for (Id k:t) mask|=blocked[rest.points[k].weld];
                    if (mask) for (Id k:t) adjacent[rest.points[k].weld]|=mask;
                }
                blocked.swap(adjacent);
            }
        }
        bool changed=false;
        for (Id i=0;i<size;++i) if (blocked[i] && factor[i]>0 && proposed[i]!=original[i]) {
            reduced[i]|=blocked[i];
            factor[i]=pass<2?.4f*factor[i]:0.f;
            changed=true;
        }
        if (!changed) {
            finish(proposed,true);
            return proposed;
        }
    }
    finish(original,false);
    return original;
}
} // namespace nane::tailoring

namespace nane::tailoring {
void occlude(const Outfit& clothes,float height,std::span<const V3> positions,std::span<std::uint8_t> covered) {
    if (positions.size()!=covered.size()) throw std::runtime_error("Invalid body coverage buffer.");
    for (const auto& g:clothes) {
        if (g.pattern.seams.empty()) continue;
        Body shell;
        append_garment(shell,g,height,{});
        Collider surface;
        surface.build(shell);
        // The open borders of a slit, armhole or hem must keep the skin
        // behind them. Count edges after welding the seam duplicates.
        std::map<std::pair<Id,Id>,Id> counts;
        for (auto f:g.sheet.faces) for (Id j=0;j<3;++j) {
            const auto a=g.sheet.points[f[j]].weld,b=g.sheet.points[f[(j+1)%3]].weld;
            ++counts[std::minmax(a,b)];
        }
        Body rim;
        for (const auto& [edge,n]:counts) if (n==1) {
            const auto a=Id(rim.vertices.size());
            rim.vertices.push_back(shell.vertices[edge.first]);
            rim.vertices.push_back(shell.vertices[edge.second]);
            rim.faces.push_back({a,a+1,a});
        }
        Collider border;
        if (!rim.faces.empty()) border.build(rim);
        const float limit=.11f*height;
        for (Id i=0;i<positions.size();++i) {
            const auto x=positions[i];
            if (covered[i] || x.y>.846f*height) continue;
            const auto q=surface.nearest(shell,x);
            if (q.distance2>limit*limit || glm::dot(q.p-x,q.n)<.0002f) continue;
            const float keep=.011f*height+std::sqrt(q.distance2);
            if (!rim.faces.empty() && border.nearest(rim,x).distance2<keep*keep) continue;
            covered[i]=1;
        }
    }
}
} // namespace nane::tailoring
