#include "hair_solver.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace nane::hair {
namespace {
V position(const CookedModelVertex& v) {
    return {v.position[0],v.position[1],v.position[2]};
}
CharacterGroomInputs surface_of(const CharacterMeshBuildResult& mesh,Simulation& sim,
                                float& eye_x,float& lip_y,float& chin_y) {
    const auto find=[&](std::string_view name){
        return std::ranges::find(mesh.submeshes,name,&CharacterSubmeshBuild::name);
    };
    const bool linked=find("gnm_skin")!=mesh.submeshes.end();
    const bool body=find("eye")!=mesh.submeshes.end();
    const auto face=find(linked?"gnm_skin":"skin");
    const auto eyes=find(linked?"gnm_eye":body?"eye":"eyes");
    if (face==mesh.submeshes.end() || eyes==mesh.submeshes.end() || !eyes->index_count ||
        mesh.vertices.size()!=mesh.skin_vertices.size())
        throw std::runtime_error("Groom requires a Studio face and eyes.");
    const auto section=[&](const auto& p) {
        if (p.first_index>mesh.indices.size() || p.index_count>mesh.indices.size()-p.first_index || p.index_count%3)
            throw std::runtime_error("Invalid character section.");
        return std::span(mesh.indices).subspan(p.first_index,p.index_count);
    };
    V lo(100),hi(-100);
    for (auto id:section(*eyes)) {
        auto p=position(mesh.vertices.at(id));
        lo=glm::min(lo,p); hi=glm::max(hi,p);
    }
    sim.origin=(lo+hi)*.5F;
    float crown=0;
    for (auto id:section(*face)) crown=std::max(crown,position(mesh.vertices.at(id)).y-sim.origin.y);
    if (crown<.055F || crown>.22F || hi.x-lo.x<.04F || hi.x-lo.x>.2F)
        throw std::runtime_error("Unsupported character head proportions.");
    sim.mm=glm::clamp(crown/103.F,.00068F,.00148F);
    eye_x=glm::clamp((hi.x-lo.x-hi.y+lo.y)*.5F/sim.mm,24.F,39.F);
    CharacterGroomInputs in;
    in.head_center=V(0);
    in.body_positions.reserve(mesh.vertices.size());
    for (const auto& v:mesh.vertices) in.body_positions.push_back((position(v)-sim.origin)/sim.mm);
    const auto indices=section(*face);
    float back=-120,wide=52;
    chin_y=-70;
    for (std::size_t i=0;i<indices.size();i+=3) {
        const auto a=indices[i],b=indices[i+1],c=indices[i+2];
        const auto p=in.body_positions.at(a);
        if (p.y < -340 || std::abs(p.x)>240) continue;
        in.head_triangles.push_back({a,b,c});
        if (p.y>5 && p.y<55) {
            back=std::min(back,p.z);
            if (p.y>14) wide=std::max(wide,std::abs(p.x));
        }
        if (p.z>10 && std::abs(p.x)<26 && p.y>-155) chin_y=std::min(chin_y,p.y);
    }
    lip_y=glm::clamp(chin_y*.59F,-83.F,-54.F);
    if (!linked && !body) {
        int k=mesh.skeleton.find_bone_index("Lip_Upper");
        if (k>=0) {
            const auto v=glm::inverse(mesh.skeleton.bones.at(k).inverse_bind_matrix)[3];
            const float y=(v.y-sim.origin.y)/sim.mm;
            if (y<-37 && y>-95) lip_y=y-3.F;
        }
    }
    sim.center={0,0,(back+18)*.5F};
    sim.radii={glm::clamp(wide,62.F,101.F),crown/sim.mm,18-sim.center.z};
    return in;
}

CharacterGroomInputs collision_surface(const CharacterMeshBuildResult& mesh,const CharacterGroomInputs& head) {
    auto all=head;
    for (const auto& s:mesh.submeshes) {
        if (s.name!="surface" && !s.name.starts_with("cloth_") && !s.name.starts_with("outfit_") &&
            !(s.name=="skin" && std::ranges::find(mesh.submeshes,"gnm_skin",&CharacterSubmeshBuild::name)!=mesh.submeshes.end()))
            continue;
        for (std::size_t k=s.first_index;k<std::size_t(s.first_index)+s.index_count;k+=3) {
            const auto a=mesh.indices.at(k),b=mesh.indices.at(k+1),c=mesh.indices.at(k+2);
            const auto p=all.body_positions.at(a);
            if (p.y>-750 && std::abs(p.x)<390 && b<all.body_positions.size() && c<all.body_positions.size())
                all.head_triangles.push_back({a,b,c});
        }
    }
    return all;
}

// Sample the actual neck, shoulders and garments under the hanging locks.
// The game needs only a vertex ID (skinned each frame) and two distances.
// A coarse occupancy grid limits the number of nearest-surface queries
// even on dense grooms. Farthest-point sampling covers the whole fall.
void fit_colliders(Simulation& sim,const Design& d,const CharacterGroomInputs& surface,
                   const CharacterHairContact& obstacles) {
    struct Sample {
        Id id{};
        V point{};
        float inset{},gap{},score{};
    };
    std::vector<Sample> samples;
    std::vector<std::uint8_t> occupied;
    const auto probe=[&](V p,float gap) {
        const auto cell=glm::floor((p+V(320,864,384))/24.F);
        if (!glm::all(glm::greaterThanEqual(cell,V(0))) ||
            !glm::all(glm::lessThan(cell,V(27,36,24)))) return;
        if (occupied.empty()) occupied.resize(std::size_t{27}*36*24);
        const Id index=Id(cell.x)+27*(Id(cell.y)+36*Id(cell.z));
        if (occupied[index]) return;
        occupied[index]=1;
        const auto hit=obstacles.nearest(p,68.F);
        if (hit.face==SIZE_MAX) return;
        const auto a=obstacles.attachment(p,hit);
        const int k=a.bary.x>=a.bary.y && a.bary.x>=a.bary.z?0:a.bary.y>=a.bary.z?1:2;
        const Id id=a.indices[k];
        const auto q=surface.body_positions.at(id);
        if (q.y>-64 || q.y<-735 || std::abs(q.x)>255) return;
        const float inset=glm::mix(44.F,91.F,smooth(115,234,-q.y))-
            22.F*smooth(105,205,std::abs(q.x));
        samples.push_back({id,q,inset,gap,1.F/(1+std::abs(q.y+152.F)+std::abs(q.x)*.2F)});
    };
    for (const auto& g:sim.guides) {
        if (d.layers[g.layer].zone!=Zone::scalp || g.width<=0) continue;
        const bool weave=g.type==Guide::Type::weave;
        const float gap=std::clamp(g.width*(weave?1.03F:g.type==Guide::Type::tail?.67F:.27F),2.F,30.F);
        for (const auto& p:g.points) {
            if (p.y>-78 || p.y<-805) continue;
            probe(p,gap);
            if (weave || g.type==Guide::Type::tail) {
                probe(p+V(27,0,0),gap);
                probe(p-V(27,0,0),gap);
            }
        }
    }
    if (samples.empty()) return;
    for (Id k=0;k<TressFxStrands::max_contacts;++k) {
        const auto& best=*std::ranges::max_element(samples,{},&Sample::score);
        if (k && best.score<.27F) break;
        sim.colliders.push_back({best.id,(best.inset+best.gap)*sim.mm,best.inset*sim.mm});
        for (auto& s:samples) {
            const auto diff=(best.point-s.point)/std::min(best.inset,s.inset);
            const float score=glm::dot(diff,diff);
            s.score=k?std::min(s.score,score):score;
        }
    }
}

} // namespace
Id hash(Id x) noexcept {
    x^=x>>16; x*=0x7feb352dU;
    x^=x>>15; x*=0x846ca68bU;
    return x^(x>>16);
}
float noise(Id x) noexcept { return float(hash(x)>>8)*(1.F/16777216.F); }
V unit(V x,V fallback) noexcept {
    const float q=glm::dot(x,x);
    return q>1.e-10F?x/std::sqrt(q):fallback;
}
V along(std::span<const V> path,float t) noexcept {
    if (path.empty()) return {};
    if (path.size()==1) return path.front();
    const float i=glm::clamp(t,0.F,1.F)*float(path.size()-1);
    const auto k=std::min(std::size_t(i),path.size()-2);
    return glm::mix(path[k],path[k+1],i-float(k));
}

Solver::Solver(const Design& d,const CharacterMeshBuildResult& mesh)
    :design(d),surface(surface_of(mesh,sim,eye_x,lip_y,chin_y)),skin(surface),
     obstacles(collision_surface(mesh,surface)) {}

Root Solver::project(V from,V dir,float range) const {
    const auto h=skin.cast(from,dir,range);
    if (h.face==SIZE_MAX) return {};
    const V p=from+dir*h.distance;
    auto a=skin.attachment(p,h);
    a.bary=glm::clamp(a.bary,0.F,1.F);
    a.bary/=std::max(.0001F,a.bary.x+a.bary.y+a.bary.z);
    return {a.indices,a.bary,p,h.normal};
}
Root Solver::radial(V d) const {
    const auto v=unit(d*sim.radii);
    return project(sim.center+v*165.F,-v,130.F);
}
Root Solver::front(float x,float y) const {
    return project({x,y,105},{0,0,-1},170);
}

Simulation Solver::solve() {
    for (layer=0;layer<design.layers.size();++layer) {
        const auto& l=design.layers[layer];
        if (!l.enabled || l.density==0) continue;
        seed=design.seed;
        for (unsigned char c:l.id) seed=hash(seed^c);
        if (l.zone==Zone::scalp) scalp();
        else facial();
    }
    if (design.tressfx && design.collisions && !design.surface_only)
        fit_colliders(sim,design,surface,obstacles);
    return std::move(sim);
}
Simulation simulate(const Design& d,const CharacterMeshBuildResult& mesh) {
    if (d.layers.size()>20 || d.steps<0 || d.steps>120 || d.quality<0 || d.quality>2)
        throw std::runtime_error("Groom simulation exceeds design limits.");
    return Solver(d,mesh).solve();
}

void Solver::settle(Guide g) {
    auto& x=g.points;
    if (x.size()<2 || x.size()>256 || g.root.weights==V(0)) return;
    if (sim.guides.size()>=12000 || sim.particles+x.size()>180000)
        throw std::runtime_error("Groom guide budget exceeded. Reduce layer density or quality.");
    const Layer& l=design.layers[layer];
    g.layer=layer;
    const bool lock=g.type==Guide::Type::lock;
    const bool face=l.zone!=Zone::scalp;
    const bool tied=g.type==Guide::Type::weave || g.type==Guide::Type::knot;
    if (!face && (l.form==Form::loose || l.form==Form::swept) && l.path.empty() && x.size()>12) {
        // Blend the bend where the roots leave the crown and the bend
        // into the free length before assigning physical rest lengths.
        for (int pass=0;pass<3;++pass) {
            V previous=x.front();
            for (std::size_t i=1;i+1<x.size();++i) {
                const V point=x[i];
                x[i]=point*.54F+(previous+x[i+1])*.23F;
                previous=point;
            }
        }
    }
    const float last=float(x.size()-1);
    const V start=x.front();
    std::vector<unsigned char> pin(x.size());
    pin[0]=1;
    const auto attached=std::clamp<std::size_t>(g.attached_points,1,x.size());
    std::fill_n(pin.begin(),attached,std::uint8_t{1});
    if (lock && (l.form==Form::ponytail || l.form==Form::braid || l.form==Form::bun) && g.weight>.9F)
        pin.back()=1;
    for (const auto& edit:l.edits) {
        const float k=edit.guide>=0 ? float(Id(edit.guide)==g.id)
            : 1-smooth(0,edit.radius,glm::distance(edit.center,start));
        if (!(k>0)) continue;
        g.cards=true;
        g.width=std::min(80.F,g.width*glm::mix(1.F,edit.width,k));
        if (k*edit.scale==0 && k>=.999F) return;
        for (std::size_t i=1;i<x.size();++i) {
            const float t=float(i)/last;
            const float a=(t-edit.at)/.22F;
            V next=start+(x[i]-start)*edit.scale;
            if (!edit.path.empty()) next=start+along(edit.path,t)-edit.path.front();
            next+=edit.offset*(std::exp(-a*a)*std::min(1.F,t/edit.at));
            x[i]=glm::mix(x[i],next,k);
            if (!(glm::length(x[i]-start)<=2000)) throw std::runtime_error("Guide edit exceeds 2 m.");
            if (edit.pin && int(i)==std::max(1,int(std::round(last*edit.at)))) pin[i]=1;
        }
    }
    const auto rest=x;
    std::vector<float> lengths(x.size());
    for (std::size_t i=1;i<x.size();++i) lengths[i]=glm::distance(x[i-1],x[i]);
    auto prior=x;
    const float stiffness=glm::mix(.012F,.65F,l.stiffness*l.stiffness);
    const float mean_length=std::accumulate(lengths.begin(),lengths.end(),0.F)/last;
    // A centimetre of stubble has far less leverage than a long lock. Limit
    // each step relative to the sampling distance, including short edge fuzz.
    const float accel=(face?.02F:std::min(.68F,mean_length*.051F))*l.gravity;
    const float clearance=lock?std::min(face?.32F:1.5F,g.width*.19F):g.width*(g.attached_points?.68F:.82F);
    const int steps=(face && l.length<25)?std::min(design.steps,5):design.steps;
    for (int s=0;s<steps;++s) {
        float change=0;
        for (std::size_t i=1;i<x.size();++i) {
            if (pin[i]) continue;
            const V v=(x[i]-prior[i])*.79F;
            prior[i]=x[i];
            x[i]+=v-V(0,accel,0);
            x[i]=glm::mix(x[i],rest[i],stiffness);
        }
        for (int it=0;it<3;++it) {
            for (std::size_t i=1;i<x.size();++i) {
                const std::size_t k=(it%2)?x.size()-i:i;
                const V delta=x[k]-x[k-1];
                const float d=glm::length(delta);
                if (d<1.e-5F) continue;
                const V correction=delta*((d-lengths[k])/d);
                if (!pin[k]) x[k]-=correction*(pin[k-1]?1.F:.5F);
                if (!pin[k-1]) x[k-1]+=correction*(pin[k]?1.F:.5F);
                if (k+1<x.size() && !pin[k]) {
                    const V bend=(x[k+1]-rest[k+1]+x[k-1]-rest[k-1])*.5F;
                    x[k]=glm::mix(x[k],rest[k]+bend,.34F);
                }
            }
        }
        for (std::size_t i=1;i<x.size();++i) {
            if (pin[i]) continue;
            if (design.collisions && (s==steps-1 || (s%3==0 && (!lock || !face)))) {
                const float radius=clearance*std::min(1.F,float(i)*.7F);
                const auto hit=obstacles.nearest(x[i],radius+std::min(30.F,glm::length(x[i]-prior[i])+3.F));
                if (hit.distance<radius && hit.face!=SIZE_MAX) {
                    x[i]+=hit.normal*(radius-hit.distance);
                    ++sim.contacts;
                }
            }
            change=std::max(change,glm::distance(prior[i],x[i]));
        }
        if (s==steps-1) sim.max_change=std::max(sim.max_change,change);
    }
    if (steps) {
        // A final length projection avoids a progressive extension down the
        // chain. On contact, intersect the distance sphere with the tangent
        // plane instead of pushing endpoints apart. Keep explicit pins fixed.
        const bool fixed=std::find(pin.begin()+attached,pin.end(),1)!=pin.end();
        // A long lock tied at both ends converges slowly if only half
        // the separation error reaches each free particle. Over-relax
        // the interior pairs and keep the two endpoints exactly pinned.
        const int passes=fixed?64:1;
        for (int pass=0;pass<passes;++pass) {
            float worst=0.F;
            for (std::size_t j=1;j<x.size();++j) {
                const std::size_t i=(pass%2)?x.size()-j:j;
                const float len=glm::distance(x[i-1],x[i]);
                if (len<.00001F || (pin[i] && pin[i-1])) continue;
                worst=std::max(worst,std::abs(len-lengths[i])/std::max(.5F,lengths[i]));
                const auto correction=(x[i]-x[i-1])*(1.F-lengths[i]/len);
                if (!pin[i]) x[i]-=correction*((!fixed || pin[i-1])?1.F:.79F);
                if (fixed && !pin[i-1]) x[i-1]+=correction*(pin[i]?1.F:.79F);
            }
            if (worst<.001F) break;
        }
        if (design.collisions) {
            for (std::size_t i=1;i<x.size();++i) {
                if (pin[i]) continue;
                const auto delta=x[i]-x[i-1];
                const auto direction=unit(delta,unit(rest[i]-rest[i-1]));
                const auto radius=clearance*std::min(1.F,float(i)*.7F);
                if (!fixed) x[i]=x[i-1]+direction*lengths[i];
                const auto hit=obstacles.nearest(x[i],radius+3.F);
                if (hit.face==SIZE_MAX || hit.distance>=radius) continue;
                const float need=radius-hit.distance;
                const float normal=glm::dot(x[i]-x[i-1],hit.normal)+need;
                if (fixed) x[i]+=hit.normal*need;
                else if (normal>=lengths[i]) {
                    // Immediately above a root the requested radius can exceed
                    // the segment length. The furthest valid point still lies
                    // on its rest sphere, even if the clearance has to shrink.
                    x[i]=x[i-1]+lengths[i]*hit.normal;
                }
                else {
                    const V tangent=unit(direction-hit.normal*glm::dot(direction,hit.normal),
                        unit(glm::cross(hit.normal,V(0,0,1)),V(1,0,0)));
                    const auto extent=std::sqrt(std::max(0.F,lengths[i]*lengths[i]-normal*normal));
                    x[i]=x[i-1]+normal*hit.normal+extent*tangent;
                }
                ++sim.contacts;
            }
        }
    }
    for (std::size_t i=1;i<x.size();++i) {
        const float dist=glm::distance(x[i],x[i-1]);
        if (!(dist<3000)) throw std::runtime_error("Unstable hair simulation.");
        if (lengths[i]>.5F) sim.max_stretch=std::max(sim.max_stretch,std::abs(dist/lengths[i]-1));
    }
    if (tied && g.width<=0) return;
    sim.particles+=Id(x.size());
    sim.guides.push_back(std::move(g));
}
} // namespace nane::hair
