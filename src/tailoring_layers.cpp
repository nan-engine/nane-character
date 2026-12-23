#include "tailoring.hpp"

#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>

namespace nane::tailoring {
namespace {
V3 unit(V3 v,V3 fallback={0,0,1}) {
    const auto l2=glm::dot(v,v);
    return l2>1.e-18f?v/std::sqrt(l2):fallback;
}
} // namespace

float quilt_profile(const Fabric& f,V2 local) noexcept {
    if (!f.quilt || !f.fill) return 1.f;
    const float x=std::abs(std::sin(3.14159265f*local.y/f.quilt));
    // The cloth is sewn through the batt at the valley of each channel.
    return .18f+.82f*std::sqrt(x);
}

void ClothShell::build(const Pattern& p,const Sheet& s) {
    const auto n=Id(s.points.size());
    if (n>max_points || s.positions.size()!=n || (!s.loft.empty() && s.loft.size()!=n) ||
        (!s.gauge.empty() && s.gauge.size()!=n))
        throw std::runtime_error("Inconsistent cloth surface.");
    direction_.resize(n);
    base_.assign(n,0);
    rest_.assign(n,0);
    softness_.assign(n,0);
    space_.assign(n,1);
    curvature_.resize(n);
    std::vector<Id> count(n);
    padded_=false;
    for (Id i=0;i<n;++i) {
        const auto& v=s.points[i];
        const auto& f=p.panels.at(v.panel).fabric;
        base_.at(v.weld)+=f.thickness+f.lining;
        rest_[v.weld]+=f.fill*quilt_profile(f,v.local);
        softness_[v.weld]+=f.softness;
        padded_|=f.fill>0;
        ++count[v.weld];
    }
    struct Edge {Id a,b,count;};
    std::map<std::pair<Id,Id>,Edge> edges;
    for (auto t:s.faces) for (Id k=0;k<3;++k) {
        const auto a=t[k],b=t[(k+1)%3];
        auto& e=edges[std::minmax(s.points[a].weld,s.points[b].weld)];
        e.a=a;e.b=b;++e.count;
    }
    borders_.clear();
    std::vector<bool> edge(n);
    for (const auto& [key,e]:edges) if (e.count==1) {
        edge[key.first]=edge[key.second]=true;
        borders_.push_back({e.a,e.b});
    }
    hems_.clear();
    if (padded_) {
        // A turned edge closes the batt. Stitch channels terminate inside
        // this strip. The edge itself has a continuous bending radius.
        struct Ends {Id a{},c{},valence{};};
        std::vector<Ends> adjacent(n);
        for (auto [a,b]:borders_) for (Id i:{a,b}) {
            auto& e=adjacent[i];
            (e.valence?e.c:e.a)=i==a?b:a;
            ++e.valence;
        }
        for (Id i=0;i<n;++i) {
            const auto& v=s.points[i];
            const auto& f=p.panels[v.panel].fabric;
            if (!edge[v.weld] || !f.fill) continue;
            rest_[v.weld]+=.88f*f.fill*(1-quilt_profile(f,v.local));
            const auto [a,c,degree]=adjacent[i];
            if (degree!=2) continue; // Do not bridge panel ends or slit tips.
            const V2 ease{1+f.ease,1+f.length_ease};
            const auto u=(v.local-s.points[a].local)*ease,w=(s.points[c].local-v.local)*ease;
            const float l=glm::length(u),r=glm::length(w);
            if (l<1.e-6f || r<1.e-6f) continue;
            // Preserve designed turns in the pattern. On a straight run,
            // allow a gentle curve proportional to local sample length.
            const float turn=std::max(glm::length(u/l-w/r),std::min(.55f,.5f*(l+r)/(.012f+4*f.fill)));
            const float stiffness=(.68f+.30f*f.bend)*f.fill/(.005f+f.fill);
            if (turn<1.95f) hems_.push_back({a,i,c,turn,stiffness});
        }
    }
    for (Id i=0;i<n;++i) {
        const auto j=s.points[i].weld;
        if (i==j) {
            const float mean=1.f/count[j];
            base_[i]*=mean;
            softness_[i]*=mean;
            rest_[i]*=mean*(edge[j]?.42f:count[j]>1?.32f:1.f);
        } else {
            base_[i]=base_[j];rest_[i]=rest_[j];softness_[i]=softness_[j];
        }
    }
    const auto total=2*n+4*borders_.size();
    positions.resize(total);
    normals.resize(total);
    source.resize(total);
    faces=s.faces;
    faces.reserve(2*s.faces.size()+2*borders_.size());
    for (Id i=0;i<n;++i) source[i]=source[i+n]=i;
    for (auto t:s.faces) faces.push_back({t[0]+n,t[2]+n,t[1]+n});
    Id first=2*n;
    for (auto [a,b]:borders_) {
        source[first]=source[first+2]=a;
        source[first+1]=source[first+3]=b;
        faces.push_back({first,first+2,first+1});
        faces.push_back({first+1,first+2,first+3});
        first+=4;
    }
    update(s);
}

void ClothShell::bend_edges(Sheet& s,std::span<const float> inverse_mass) const {
    auto& x=s.positions;
    if (inverse_mass.size()!=x.size() || x.size()!=base_.size())
        throw std::runtime_error("Inconsistent edge constraints.");
    for (const auto& h:hems_) {
        const auto u=x[h.b]-x[h.a],v=x[h.c]-x[h.b];
        const float l=glm::length(u),r=glm::length(v);
        if (l<1.e-6f || r<1.e-6f) continue;
        // Distance from the middle point to its arc-length interpolant,
        // distributed by inverse mass without pulling the whole hem in.
        const float a=r/(l+r),c=l/(l+r);
        const auto bend=a*u-c*v;
        const float d=glm::length(bend),limit=h.turn*a*l;
        if (d<=limit) continue;
        const auto wa=inverse_mass[h.a],wb=inverse_mass[h.b],wc=inverse_mass[h.c];
        const float denominator=wa*a*a+wb+wc*c*c;
        if (denominator<=0) continue;
        const auto shift=bend*(h.stiffness*(1-limit/d)/denominator);
        x[h.a]+=shift*(wa*a);
        x[h.b]-=shift*wb;
        x[h.c]+=shift*(wc*c);
    }
}

void ClothShell::reset_fill(Sheet& s) const {
    if (s.gauge.empty()) s.gauge=base_;
    else for (Id i=0;i<s.gauge.size();++i) s.gauge[i]=std::min(s.gauge[i],base_[i]);
    if (!padded_) {s.loft.clear();return;}
    if (s.loft.empty()) s.loft=rest_;
    else for (Id i=0;i<s.loft.size();++i) s.loft[i]=std::min(s.loft[i],rest_[i]);
}
void ClothShell::limit(Id point,float space) noexcept {
    space_[point]=std::min(space_[point],std::max(0.f,space));
}
void ClothShell::compress(Sheet& s,std::span<const float> pressure) {
    for (Id i=0;i<s.points.size();++i) {
        const auto j=s.points[i].weld;
        if (pressure[j]<=0) continue;
        if (i==j) {
            const auto space=(s.gauge[i]+(padded_?s.loft[i]:0.f))*(1.f-pressure[i]);
            if (padded_) s.loft[i]=std::max(0.f,space-s.gauge[i]);
            s.gauge[i]=std::min(s.gauge[i],std::max(.00005f,space));
        } else {
            s.gauge[i]=s.gauge[j];
            if (padded_) s.loft[i]=s.loft[j];
        }
    }
    project(s);
}
void ClothShell::directions(const Sheet& s) {
    std::fill(direction_.begin(),direction_.end(),V3(0));
    for (auto t:s.faces) {
        const auto a=s.positions[t[0]];
        const auto normal=unit(glm::cross(s.positions[t[1]]-a,s.positions[t[2]]-a),V3(0));
        for (Id i:t) direction_[s.points[i].weld]+=normal;
    }
    // Keep extrusion inside the cone of incident face normals. At a tight
    // pleat an area-weighted normal can point through the shorter face.
    for (Id i=0;i<s.points.size();++i) if (s.points[i].weld==i) direction_[i]=unit(direction_[i]);
    // Distribute the offset around a turned edge before enforcing the
    // cone of its incident triangles. Its two skins stay attached.
    for (const auto& h:hems_) {
        const auto a=s.points[h.a].weld,b=s.points[h.b].weld,c=s.points[h.c].weld;
        normals[b]=unit(direction_[b]+.48f*(direction_[a]+direction_[c]),direction_[b]);
    }
    for (const auto& h:hems_) {
        const auto b=s.points[h.b].weld;
        direction_[b]=normals[b];
    }
    for (float minimum:{.07f,.03f,.009f,.002f}) {
        bool corrected=false;
        for (auto t:s.faces) {
            const auto a=s.positions[t[0]];
            const auto n=unit(glm::cross(s.positions[t[1]]-a,s.positions[t[2]]-a),V3(0));
            for (Id i:t) {
                auto& d=direction_[s.points[i].weld];
                const float cosine=glm::dot(n,d);
                if (cosine>=minimum) continue;
                d=unit(d+n*(minimum-cosine),d);
                corrected=true;
            }
        }
        if (!corrected) break;
    }
    for (Id i=0;i<s.points.size();++i) {
        const auto j=s.points[i].weld;
        direction_[i]=j==i?unit(direction_[i]):direction_[j];
    }
}
bool ClothShell::ease_folds(Sheet& s,float spacing,float margin) {
    // At a junction the normals can span more than a hemisphere. There
    // is then no nonzero thickness that can be extruded without going
    // through a neighbouring panel. Open just the offending triangle
    // using the gradient of its signed area, shared by all sewn copies.
    auto& x=s.positions;
    bool changed=false;
    for (int iteration=0;iteration<10;++iteration) {
        bool adjusted=false;
        for (auto t:s.faces) {
            for (Id& k:t) k=s.points[k].weld;
            const auto [i,j,k]=t;
            const auto u=x[j]-x[i],v=x[k]-x[i];
            const auto normal=glm::cross(u,v);
            const float area=glm::length(normal);
            if (area<1.e-11f) continue;
            for (Id corner:t) {
                const auto n=direction_[corner];
                const float projected=glm::dot(n,normal);
                if (projected>=margin*area) continue;
                const auto b=glm::cross(v,n),c=glm::cross(n,u),a=-b-c;
                const float w=glm::dot(a,a)+glm::dot(b,b)+glm::dot(c,c);
                if (w<1.e-14f) continue;
                const float lambda=std::min(((margin+.065f)*area-projected)/w,.14f*spacing/std::sqrt(w));
                x[i]+=lambda*a;x[j]+=lambda*b;x[k]+=lambda*c;
                adjusted=true;
            }
        }
        if (!adjusted) break;
        changed=true;
        for (Id i=0;i<x.size();++i) x[i]=x[s.points[i].weld];
        directions(s);
    }
    if (changed) project(s);
    return changed;
}
void ClothShell::settle(Sheet& s,std::span<const float> strain) {
    directions(s);
    {
        std::fill(curvature_.begin(),curvature_.end(),0.f);
        for (auto t:s.faces) for (Id k=0;k<3;++k) {
            const auto a=s.points[t[k]].weld,b=s.points[t[(k+1)%3]].weld;
            const auto d=s.positions[a]-s.positions[b],dn=direction_[a]-direction_[b];
            const float l2=std::max(1.e-10f,glm::dot(d,d));
            const float bend=std::sqrt(glm::dot(dn,dn)/l2);
            curvature_[a]=std::max(curvature_[a],bend);
            curvature_[b]=std::max(curvature_[b],bend);
            // Converging normals bound how much volume fits inside a bend.
            const float closing=-glm::dot(d,dn);
            if (closing>1.e-9f) {
                const float room=.68f*l2/closing;
                limit(a,room);
                limit(b,room);
            }
        }
        if (padded_) for (Id i=0;i<s.points.size();++i) {
            const auto j=s.points[i].weld;
            if (i!=j) {s.loft[i]=s.loft[j];continue;}
            const float stress=rest_[i]*curvature_[i]+.45f*strain[i];
            const float target=rest_[i]/(1.f+softness_[i]*stress);
            const float response=target<s.loft[i]?.42f:.05f+.08f*(1-softness_[i]);
            const float space=std::max(0.f,space_[i]-base_[i]);
            s.loft[i]=std::min(space,glm::mix(s.loft[i],target,response));
        }
    }
    for (Id i=0;i<s.points.size();++i) {
        const auto j=s.points[i].weld;
        if (j!=i) {s.gauge[i]=s.gauge[j];continue;}
        const auto relaxed=glm::mix(s.gauge[i],base_[i],.19f);
        s.gauge[i]=std::min(relaxed,std::max(.00005f,space_[i]));
    }
    std::fill(space_.begin(),space_.end(),1.f);
    project(s);
}
void ClothShell::occlusion(const Sheet& s,std::span<V2> output) const {
    if (output.size()!=s.points.size()) throw std::runtime_error("Invalid fabric occlusion buffer.");
    // Integrate the local horizon of the actual fold. UV copies at a seam
    // must contribute to the same lighting sample on both panels.
    std::fill(output.begin(),output.end(),V2(0));
    for (auto t:s.faces) for (Id i=0;i<3;++i) {
        const auto a=t[i],b=t[(i+1)%3],c=t[(i+2)%3];
        const auto u=unit(positions[b]-positions[a],V3(0));
        const auto v=unit(positions[c]-positions[a],V3(0));
        const auto n=normals[a];
        const float angle=std::sqrt(std::max(0.f,.5f-.5f*glm::dot(u,v)));
        const float horizon=std::max(0.f,.5f*glm::dot(n,u+v));
        output[s.points[a].weld]+=V2(angle*horizon,angle);
    }
    for (Id i=0;i<output.size();++i) {
        auto& value=output[i];
        if (s.points[i].weld!=i) {value=output[s.points[i].weld];continue;}
        const float horizon=value.x/std::max(value.y,.001f);
        value.x=.36f+.64f*std::exp(-6.f*horizon);
    }
}

void ClothShell::turn(const Sheet& s,std::span<const FoldTurn> turns) {
    if (turns.empty()) return;
    for (const auto& t:turns) direction_.at(t.point)=t.outward;
    for (Id i=0;i<s.points.size();++i) direction_[i]=direction_[s.points[i].weld];
    project(s);
}

void ClothShell::update(const Sheet& s) {
    directions(s);
    project(s);
}

float Collider::room(const Body& b,V3 p,V3 dir,float distance) const {
    if (b.faces.empty() || nodes_.empty()) return distance;
    const auto low=glm::min(p,p+distance*dir),high=glm::max(p,p+distance*dir);
    const auto probe=[&](auto&& self,Id k)->void {
        const auto& n=nodes_[k];
        if (glm::any(glm::lessThan(high,n.lo)) || glm::any(glm::greaterThan(low,n.hi))) return;
        if (n.right) {self(self,k+1);self(self,n.right);return;}
        for (Id j=n.first;j<n.first+n.count;++j) {
            const auto [u,v,w]=b.faces[order_[j]];
            const auto a=b.vertices[u].p;
            const auto e=b.vertices[v].p-a,f=b.vertices[w].p-a;
            const auto q=glm::cross(dir,f);
            const float det=glm::dot(e,q);
            // Only a ray entering a facing surface compresses the cloth.
            if (det<1.e-12f) continue;
            const auto off=p-a;
            const float x=glm::dot(off,q);
            if (x<0 || x>det) continue;
            const auto r=glm::cross(off,e);
            const float y=glm::dot(dir,r);
            if (y<0 || x+y>det) continue;
            const float d=glm::dot(f,r)/det;
            if (d>=0) distance=std::min(distance,d);
        }
    };
    probe(probe,0);
    return distance;
}

bool ClothShell::confine(Sheet& s,const Body& body,const Collider& collider) {
    if (body.faces.empty()) return true;
    bool change=false;
    for (Id i=0;i<s.points.size();++i) {
        const auto j=s.points[i].weld;
        if (i!=j) {
            s.gauge[i]=s.gauge[j];
            if (padded_) s.loft[i]=s.loft[j];
            continue;
        }
        const float requested=s.gauge[i]+(padded_?s.loft[i]:0.f);
        const float room=collider.room(body,s.positions[i],direction_[i],requested+.0003f);
        if (room>=requested+.0003f) continue;
        const float space=std::max(.00005f,room-.0003f);
        if (padded_) s.loft[i]=std::clamp(space-s.gauge[i],0.f,s.loft[i]);
        s.gauge[i]=std::min(space,s.gauge[i]);
        change=true;
    }
    if (change) project(s);
    return confine_faces(s,body,collider) && !change;
}

float ClothShell::displayed_depth(Id point) const noexcept {
    // Linear skinning can shorten the layer normal in a flexed joint.
    return glm::length(positions[point]-positions[base_.size()+point]);
}

void ClothShell::project(const Sheet& s) {
    const Id n=Id(s.points.size());
    std::fill_n(normals.begin(),n,V3(0));
    for (Id i=0;i<n;++i) {
        positions[i]=s.positions[i]+direction_[i]*fitted_depth(s,i);
        positions[n+i]=s.positions[i];
        normals[n+i]=-direction_[i];
    }
    for (auto t:s.faces) {
        const auto a=positions[t[0]];
        const auto normal=glm::cross(positions[t[1]]-a,positions[t[2]]-a);
        for (Id i:t) normals[s.points[i].weld]+=normal;
    }
    for (Id i=0;i<n;++i) {
        const auto j=s.points[i].weld;
        normals[i]=i==j?unit(normals[i],direction_[i]):normals[j];
    }
    Id first=2*n;
    for (auto [a,b]:borders_) {
        const auto rim=unit(glm::cross(positions[b]-positions[a],direction_[a]+direction_[b]),{0,1,0});
        positions[first]=positions[a];positions[first+1]=positions[b];
        positions[first+2]=positions[a+n];positions[first+3]=positions[b+n];
        // Shade the turn from the face cloth to the lining without
        // smoothing a material boundary across unrelated UV islands.
        for (Id j:{a,b}) {
            const auto k=first+Id(j==b);
            const float round=.68f*glm::smoothstep(0.f,.01f,rest_[j]);
            normals[k]=unit(rim+round*direction_[j],rim);
            normals[k+2]=unit(rim-round*direction_[j],rim);
        }
        first+=4;
    }
}
} // namespace nane::tailoring
