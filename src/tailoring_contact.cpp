#include "tailoring.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

namespace nane::tailoring {
namespace {
float sq(V3 x) {return glm::dot(x,x);}
V3 unit(V3 x) {return sq(x)>1.e-18f?x*glm::inversesqrt(sq(x)):V3(0);}
V3 centre(const Surface& t) {return (t[0]+t[1]+t[2])/3.f;}
V3 side(const Surface& t) {return glm::cross(t[1]-t[0],t[2]-t[0]);}
// Two offset triangles can meet while their linings are still separate.
// Find a separating plane and the fraction of both relaxed depths which
// fits up to it. Work in local coordinates so a sub-mm gap is measurable.
float available_depth(const Surface& u,const Surface& v,const Surface& du,const Surface& dv,
                      V3 na,V3 nb,V3 delta) {
    float best=0;
    const auto test=[&](V3 n) {
        if (sq(n)<1.e-16f) return;
        if (glm::dot(delta,n)<0) n=-n;
        float limit=1;
        for (Id i=0;i<3;++i) {
            const auto closure=std::max(0.f,-glm::dot(du[i],n));
            for (Id j=0;j<3;++j) {
                const auto space=glm::dot(u[i]-v[j],n);
                const auto travel=closure+std::max(0.f,glm::dot(dv[j],n));
                if (space<=best*travel) return;
                if (space<limit*travel) limit=space/travel;
            }
        }
        best=std::max(best,limit);
    };
    test(na-nb);
    if (best<1) test(na);
    if (best<1) test(nb);
    if (best<1) test(delta);
    for (Id i=0;i<3 && best<1;++i) {
        const auto edge=u[i]-u[(i+1)%3];
        test(glm::cross(na,edge));
        for (Id j=0;j<3 && best<1;++j) test(glm::cross(edge,v[j]-v[(j+1)%3]));
    }
    return best;
}
} // namespace

// A narrow ridge can pass through the exterior between three valid
// thickness samples. Bound the whole wedge against the actual contact
// triangle. A collision on the lining itself needs a sheet correction.
bool ClothShell::confine_faces(Sheet& s,const Body& body,const Collider& collider) {
    bool clear=true;
    auto& pressure=curvature_; // Scratch storage after settle.
    const Id n=Id(s.faces.size());
    for (int pass=0;pass<3;++pass) {
        std::fill(pressure.begin(),pressure.end(),0.f);
        bool any=false;
        for (Id k=0;k<faces.size()-n;++k) {
            const auto face=faces[k<n?k:k+n]; // Skip the lining.
            const Surface out{positions[face[0]],positions[face[1]],positions[face[2]]};
            const auto hit=collider.crossing(body,out);
            if (!hit) continue;
            clear=false;
            const auto [a,b,c]=body.faces[hit->face];
            const Surface obstacle{body.vertices[a].p,body.vertices[b].p,body.vertices[c].p};
            Surface in{},offset{};
            for (Id i=0;i<3;++i) {
                in[i]=s.positions[source[face[i]]];
                offset[i]=out[i]-in[i];
            }
            if (crosses_face(in,obstacle) || crosses_face(obstacle,in)) continue;
            const Surface fixed{V3(0),V3(0),V3(0)};
            const auto fraction=available_depth(in,obstacle,offset,fixed,unit(side(in)),hit->n,centre(in)-centre(obstacle));
            for (Id id:face) {
                const auto j=s.points[source[id]].weld;
                if (s.gauge[j]<=.00005f && (s.loft.empty() || s.loft[j]<=0)) continue;
                pressure[j]=std::max(pressure[j],1-.92f*fraction);
                any=true;
            }
        }
        if (!any) break;
        compress(s,pressure);
    }
    return clear;
}

void ClothContact::build(const Sheet& s,const ClothShell& shell) {
    const auto n=Id(s.faces.size());
    nodes_.clear();
    nodes_.reserve(2*n);
    order_.resize(n);
    bounds_.resize(n);
    roots_.resize(n);
    for (Id i=0;i<n;++i) for (Id k=0;k<3;++k)
        roots_[i][k]=s.points[s.faces[i][k]].weld;
    // A shell cell encloses one exterior triangle, its lining and up to
    // three free edges. Share one broad phase with the material sheet.
    std::map<std::pair<Id,Id>,Id> border;
    for (Id i=2*n;i<shell.faces.size();i+=2) {
        const auto t=shell.faces[i];
        border.emplace(std::minmax(shell.source[t[0]],shell.source[t[2]]),i);
    }
    rims_.assign(n,{});
    for (Id i=0;i<n;++i) for (Id k=0;k<3;++k) {
        const auto face=s.faces[i];
        const auto it=border.find(std::minmax(face[k],face[(k+1)%3]));
        if (it!=border.end()) rims_[i][k]=it->second;
    }
    offsets_.resize(s.points.size());
    weights_.resize(s.points.size());
    std::iota(order_.begin(),order_.end(),0U);
    if (n) split(s,0,n);
}
Id ClothContact::split(const Sheet& s,Id first,Id count) {
    const auto node=Id(nodes_.size());
    nodes_.push_back({{},first,count,0});
    if (count>5) {
        const auto at=[&](Id i){
            const auto [a,b,c]=roots_[i];
            return (s.positions[a]+s.positions[b]+s.positions[c])/3.f;
        };
        V3 lo(1.e10f),hi(-1.e10f);
        for (Id j=first;j<first+count;++j) {
            const auto x=at(order_[j]);
            lo=glm::min(lo,x);hi=glm::max(hi,x);
        }
        const auto size=hi-lo;
        const int axis=size.x>size.y?(size.x>size.z?0:2):(size.y>size.z?1:2);
        const Id h=count/2;
        const auto begin=order_.begin()+first;
        std::nth_element(begin,begin+h,begin+count,[&](Id a,Id b){
            const auto x=at(a)[axis],y=at(b)[axis];
            return x==y?a<b:x<y;
        });
        split(s,first,h);
        nodes_[node].right=split(s,first+h,count-h);
    }
    return node;
}

bool ClothContact::resolve(Sheet& s,std::span<const float> clearance,float spacing,ClothShell& shell,
                           bool first,Phase phase) {
    // Only a full, unchanged shell traversal can replace the final check.
    clear_=first && phase==Phase::thickness;
    if (nodes_.empty()) return false;
    const bool check=phase==Phase::check;
    const bool thickness=check || phase==Phase::thickness;
    const bool compress=first && phase==Phase::drape;
    const auto& x=s.positions;
    const auto current=[&](Triangle ids) {return Surface{x[ids[0]],x[ids[1]],x[ids[2]]};};
    const auto box=[](const Surface& t){
        return Box{glm::min(t[0],glm::min(t[1],t[2])),glm::max(t[0],glm::max(t[1],t[2]))};
    };
    const auto merge=[](Box a,Box b){return Box{glm::min(a.lo,b.lo),glm::max(a.hi,b.hi)};};
    const auto overlap=[](const Box& a,const Box& b) {
        return glm::all(glm::lessThanEqual(a.lo,b.hi)) && glm::all(glm::lessThanEqual(b.lo,a.hi));
    };
    for (Id i=0;i<roots_.size();++i) {
        const auto ids=roots_[i];
        bounds_[i]=box(current(ids));
        if (thickness) {
            for (Id k:ids) {
                bounds_[i].lo=glm::min(bounds_[i].lo,shell.positions[k]);
                bounds_[i].hi=glm::max(bounds_[i].hi,shell.positions[k]);
            }
        } else if (compress) {
            // Include the relaxed loft. Compressed cells need a chance to
            // expand again as soon as the opposing panel moves away.
            auto outside=current(ids);
            for (Id k=0;k<3;++k) outside[k]-=shell.normals[x.size()+ids[k]]*shell.depth(ids[k]);
            bounds_[i]=merge(bounds_[i],box(outside));
        }
    }
    for (auto i=nodes_.size();i-->0;) {
        auto& node=nodes_[i];
        if (node.right) {
            node.box=merge(nodes_[i+1].box,nodes_[node.right].box);
            node.dirty=nodes_[i+1].dirty || nodes_[node.right].dirty;
        } else {
            node.dirty=first;
            for (Id j=node.first;!node.dirty && j<node.first+node.count;++j) {
                const auto [a,b,c]=roots_[order_[j]];
                node.dirty=moved(a)||moved(b)||moved(c);
            }
            node.box=bounds_[order_[node.first]];
            for (auto j=node.first+1;j<node.first+node.count;++j) node.box=merge(node.box,bounds_[order_[j]]);
        }
    }
    std::fill(offsets_.begin(),offsets_.end(),V3(0));
    std::fill(weights_.begin(),weights_.end(),0.f);
    bool found=false;
    const auto outer=[&](Id face) {
        const auto [a,b,c]=shell.faces[face];
        return Surface{shell.positions[a],shell.positions[b],shell.positions[c]};
    };
    const auto intersects=[&](const Surface& a,const Surface& b) {
        return overlap(box(a),box(b)) && (crosses_face(a,b) || crosses_face(b,a));
    };
    const auto pinch=[&](Id f,float compression) {
        clear_=false;
        for (Id k:roots_[f]) {
            if (!check && s.gauge[k]<=.00005f && (s.loft.empty() || s.loft[k]<=0)) continue;
            weights_[k]=std::max(weights_[k],compression);
            found=true;
        }
    };
    const auto rim_hits=[&](Id i,Id j,const Surface& lining,const Surface& outside) {
        for (Id side:rims_[i]) if (side) for (Id k:{side,side+1}) {
            const auto edge=outer(k);
            if (intersects(edge,lining) || intersects(edge,outside)) return true;
            for (Id other:rims_[j]) if (other &&
                    (intersects(edge,outer(other)) || intersects(edge,outer(other+1)))) return true;
        }
        return false;
    };
    if (thickness) for (Id i=0;i<roots_.size();++i) {
        const auto in=current(roots_[i]),out=outer(i);
        if ((!check && glm::dot(side(in),side(out))<0) || intersects(in,out)) pinch(i,.54f);
    }
    const auto pair=[&](Id i,Id j){
        if (!overlap(bounds_[i],bounds_[j])) return;
        const auto a=roots_[i],b=roots_[j];
        if (thickness) {
            // Small faces on the inside of a sharp bend and hem strips
            // need a final test with their actual, updated normals.
            const auto u=current(a),v=current(b),p=outer(i),q=outer(j);
            if (intersects(u,v)) {
                clear_=false;
                if (!check) return; // This requires moving the sheet.
            } else if (!intersects(p,q) && !intersects(u,q) && !intersects(p,v) &&
                       !rim_hits(i,j,v,q) && !rim_hits(j,i,u,p)) return;
            pinch(i,.49f);
            pinch(j,.49f);
            return;
        }
        Id shared=UINT32_MAX;
        for (Id k:a) if (k==b[0] || k==b[1] || k==b[2]) {
            if (shared!=UINT32_MAX) return; // Only a common edge.
            shared=k;
        }
        const auto u=current(a),v=current(b);
        const bool crossed=(!compress || overlap(box(u),box(v))) && (crosses_face(u,v) || crosses_face(v,u));
        if (!crossed && (!compress || shared!=UINT32_MAX)) return;
        const auto na=unit(side(u)),nb=unit(side(v));
        const auto delta=centre(u)-centre(v);
        const auto outward=unit(nb-na);
        if (compress && !crossed && shared==UINT32_MAX && glm::dot(na,nb)<.35f) {
            Surface du,dv;
            for (Id k=0;k<3;++k) {
                du[k]=-shell.normals[x.size()+a[k]]*shell.depth(a[k]);
                dv[k]=-shell.normals[x.size()+b[k]]*shell.depth(b[k]);
            }
            const float fraction=available_depth(u,v,du,dv,na,nb,delta);
            if (fraction<1.f) {
                for (Id k:a) shell.limit(k,.90f*fraction*shell.depth(k));
                for (Id k:b) shell.limit(k,.90f*fraction*shell.depth(k));
            }
        }
        if (!crossed) return;
        // Find a separating plane with small normal displacement. A shared
        // vertex must stay on the plane. This also handles a fold at a seam
        // split into distinct UV islands.
        const float gap=std::min(.11f*spacing,.25f*(clearance[a[0]]+clearance[b[0]]));
        V3 axis{};
        float mid=0,best=1.e10f;
        const auto candidate=[&](V3 n) {
            if (sq(n)<1.e-14f) return;
            n=unit(n);
            if (glm::dot(n,delta)<0) n=-n;
            float left=1.e10f,right=-1.e10f;
            for (Id k:a) if (k!=shared) left=std::min(left,glm::dot(x[k],n));
            for (Id k:b) if (k!=shared) right=std::max(right,glm::dot(x[k],n));
            const float plane=shared==UINT32_MAX?.5f*(left+right):glm::dot(x[shared],n);
            const float cost=std::max(plane-left,right-plane)+gap*.5f;
            if (cost<best) {best=cost;mid=plane;axis=n;}
        };
        candidate(na);candidate(nb);candidate(outward);candidate(delta);
        for (Id k=0;k<3;++k) for (Id l=0;l<3;++l)
            candidate(glm::cross(u[k]-u[(k+1)%3],v[l]-v[(l+1)%3]));
        if (sq(axis)<.1f) return;
        const auto move=[&](Triangle t,float sign){
            for (Id k:t) if (k!=shared) {
                const float d=sign*(mid-glm::dot(x[k],axis))+.5f*gap;
                if (d<=0) continue;
                offsets_[k]+=axis*(sign*std::min(.38f*spacing,d));
                weights_[k]+=1;
                found=true;
            }
        };
        move(a,1);move(b,-1);
    };
    const auto visit=[&](auto&& self,Id i,Id j)->void {
        const auto& a=nodes_[i];
        const auto& b=nodes_[j];
        if (!a.dirty && !b.dirty) return;
        if (i!=j && !overlap(a.box,b.box)) return;
        if (i==j && a.right) {
            self(self,i+1,i+1);self(self,i+1,a.right);self(self,a.right,a.right);
        } else if (a.right && a.count>=b.count) {
            self(self,i+1,j);self(self,a.right,j);
        } else if (b.right) {
            self(self,i,j+1);self(self,i,b.right);
        } else for (Id k=a.first;k<a.first+a.count;++k)
            for (Id l=i==j?k+1:b.first;l<b.first+b.count;++l) pair(order_[k],order_[l]);
    };
    visit(visit,0,0);
    if (thickness) {
        if (found && !check) shell.compress(s,weights_);
        return found;
    }
    if (found) for (Id i=0;i<x.size();++i) {
        const auto k=s.points[i].weld;
        if (weights_[k]>0) s.positions[i]+=offsets_[k]*(1.15f/weights_[k]);
    }
    return found;
}
void Simulation::find_gaps(const Pattern& pattern,std::span<const V3> guides) {
    // Two close facing surfaces can start less than a particle radius
    // apart. Preserve their initial order in this channel. Infer the plane
    // from the placed panels, with no assumption about the skeleton axis.
    gaps_.clear();
    struct Region {V3 center{};Id count{};};
    std::array<Region,max_panels> region{};
    const auto& points=sheet_.points;
    std::vector<Id> panels(points.size());
    const auto placed=[&](Id i){
        return pattern.panels[points[i].panel].guides.empty()?sheet_.positions[i]:guides[i];
    };
    for (Id i=0;i<points.size();++i) {
        auto& r=region[points[i].panel];
        r.center+=placed(i);
        ++r.count;
        panels[points[i].weld]|=1U<<points[i].panel;
    }
    for (auto& r:region) if (r.count) r.center/=float(r.count);
    const auto gap=spacing_*2.8f;
    for (Id a=0;a<pattern.panels.size();++a) for (Id b=0;b<a;++b) {
        const auto n=unit(region[a].center-region[b].center);
        if (sq(n)<.5f) continue;
        float low=10,high=-10;
        for (Id i=0;i<points.size();++i) {
            const auto id=points[i].panel;
            if (id==a) low=std::min(low,glm::dot(n,placed(i)));
            if (id==b) high=std::max(high,glm::dot(n,placed(i)));
        }
        if (low-high>spacing_ || high-low>.65f*spacing_) continue;
        const auto mid=.5f*(low+high);
        V3 facing[2]{};
        Id hits[2]{};
        for (Id i=0;i<points.size();++i) {
            const auto id=points[i].panel;
            if (id!=a && id!=b) continue;
            const auto pos=placed(i);
            if (std::abs(glm::dot(n,pos)-mid)>gap || glm::dot(outward_[i],n)*(id==a?1.f:-1.f)>-.28f) continue;
            facing[id==a]+=pos;
            ++hits[id==a];
        }
        if (hits[0]<3 || hits[1]<3 || glm::length(facing[0]/float(hits[0])-facing[1]/float(hits[1]))>3*gap)
            continue;
        const Id mask=(1U<<a)|(1U<<b);
        for (Id i=0;i<points.size();++i) {
            const auto id=points[i].panel;
            if (id!=a && id!=b) continue;
            const bool sewn=(panels[points[i].weld]&mask)==mask;
            const auto pos=placed(i);
            const float d=glm::dot(pos,n)-mid;
            if (std::abs(d)>gap) continue;
            const auto dir=id==a?n:-n;
            if (!sewn && glm::dot(outward_[i],dir)>.1f) continue;
            const float edge=sewn?0.f:std::min(.0002f,.2f*clearance_[i]);
            gaps_.push_back({points[i].weld,dir,pos-n*d,edge});
        }
    }
}
// Retain the original side of a fold after a pose jump. A test based
// only on crossed edges cannot distinguish the two possible directions
// once a layer has passed entirely through the opposite layer.
void Simulation::closing_folds(std::span<const V3> rest,std::span<const V3> facing) {
    rest_positions_.assign(rest.begin(),rest.end());
    rest_normals_.assign(facing.begin(),facing.end());
    const auto initial=sheet_.positions;
    if (!separate_folds()) {
        sheet_.positions=initial;
        rest_positions_.clear();
        rest_normals_.clear();
        return;
    }
    for (int pass=0;pass<12;++pass) {
        limit_stretch(2,.01f);
        separate_folds();
    }
    for (Id i=0;i<initial.size();++i) follow_[i]+=sheet_.positions[i]-initial[i];
}
bool Simulation::separate_folds() {
    if (rest_positions_.empty()) return false;
    bool inverted=false;
    auto& p=sheet_.positions;
    const float cell=(steps_==0?4.5f:2.1f)*spacing_,range=1.85f*spacing_;
    const auto hash=[&](glm::ivec3 pos) {
        return (Id(pos.x)*73856093U ^ Id(pos.y)*19349663U ^ Id(pos.z)*83492791U)%Id(cells_.size());
    };
    std::fill(cells_.begin(),cells_.end(),-1);
    std::fill(sum_.begin(),sum_.end(),V3(0));
    std::fill(counts_.begin(),counts_.end(),0U);
    for (Id i=0;i<p.size();++i) {
        if (sheet_.points[i].weld!=i) continue;
        const auto c=glm::ivec3(glm::floor(p[i]/cell));
        for (int x=-1;x<=1;++x) for (int y=-1;y<=1;++y) for (int z=-1;z<=1;++z) {
            const auto key=c+glm::ivec3(x,y,z);
            for (int k=cells_[hash(key)];k>=0;k=next_[k]) {
                const auto j=Id(k);
                const auto delta=p[j]-p[i];
                if (sq(delta)>=cell*cell || glm::dot(outward_[i],outward_[j])>-.3f) continue;
                const auto before=rest_positions_[j]-rest_positions_[i];
                if (sq(before)<16*spacing_*spacing_ ||
                    glm::dot(before,rest_normals_[i]-rest_normals_[j])<spacing_*3 ||
                    glm::ivec3(glm::floor(p[j]/cell))!=key) continue;
                const auto axis=unit(outward_[i]-outward_[j]);
                const float d=glm::dot(delta,axis);
                const float tangent=sq(delta-d*axis);
                if (tangent>=range*range) continue;
                const float space=std::min(.60f*spacing_,.57f*(clearance_[i]+clearance_[j]))*
                    (1.f-tangent/(range*range));
                if (d>=space) continue;
                inverted|=d<-.65f*spacing_;
                const float a=tethers_[i].limit>0?mass_inv_[i]:0.f;
                const float b=tethers_[j].limit>0?mass_inv_[j]:0.f;
                if (a+b<=0) continue;
                const auto shift=axis*(std::min(.85f*spacing_,.95f*(space-d))/(a+b));
                sum_[i]-=a*shift;
                sum_[j]+=b*shift;
                ++counts_[i];
                ++counts_[j];
            }
        }
        const auto key=hash(c);
        next_[i]=cells_[key];
        cells_[key]=int(i);
    }
    for (Id i=0;i<p.size();++i) {
        if (counts_[i]) p[i]+=sum_[i]/float(counts_[i]);
        p[i]=p[sheet_.points[i].weld];
    }
    std::fill(counts_.begin(),counts_.end(),0U);
    for (const auto& point:sheet_.points) ++counts_[point.weld];
    return inverted;
}
void Simulation::order_surfaces() {
    if (!drag_.empty() || gaps_.empty()) return;
    auto& x=sheet_.positions;
    for (const auto& g:gaps_) {
        const float d=glm::dot(x[g.point]-g.origin,g.normal);
        if (std::abs(d)>2.5f*spacing_) continue;
        if (d<g.distance || g.distance==0)
            x[g.point]+=g.normal*(g.distance-d);
    }
    for (Id i=0;i<x.size();++i) x[i]=x[sheet_.points[i].weld];
}
} // namespace nane::tailoring
