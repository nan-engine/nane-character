#include "tailoring.hpp"
#include <glm/geometric.hpp>
#include <glm/common.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>

namespace nane::tailoring {
namespace {
using D = glm::dvec2;
using Segment = std::pair<Id,Id>;
[[noreturn]] void fail(const char* why) { throw std::runtime_error(why); }
double cross(D a, D b) { return a.x*b.y-a.y*b.x; }
double orient(D a, D b, D c) { return cross(b-a,c-a); }
bool crosses(D a, D b, D c, D d) {
    return orient(a,b,c)*orient(a,b,d)<0 && orient(c,d,a)*orient(c,d,b)<0;
}
float distance2(V2 p, V2 a, V2 b) {
    const auto edge = b-a;
    const auto v = p-a-edge*std::clamp(glm::dot(p-a,edge)/std::max(1.e-12f,glm::dot(edge,edge)),0.f,1.f);
    return glm::dot(v,v);
}
bool inside(V2 p, const Ring& r) {
    bool in = false;
    auto a = r.back();
    for (auto b : r) {
        if ((a.y>p.y)!=(b.y>p.y) && p.x < a.x+(p.y-a.y)*(b.x-a.x)/(b.y-a.y)) in = !in;
        a=b;
    }
    return in;
}
bool solid(V2 p, const Panel& panel) {
    if (!inside(p,panel.rings[0])) return false;
    for (std::size_t i=1;i<panel.rings.size();++i)
        if (inside(p,panel.rings[i])) return false;
    return true;
}
template<class F> void edges(const Pattern& p, F visit) {
    for (Id i=0;i<p.panels.size();++i)
        for (Id j=0;j<p.panels[i].rings.size();++j)
            for (Id k=0;k<p.panels[i].rings[j].size();++k) visit(Edge{i,j,k});
}
void shift(Pattern& p, Edge at, int offset) {
    for (auto& s:p.seams) for (auto* e:{&s.a,&s.b})
        if (e->panel==at.panel && e->ring==at.ring && e->corner>at.corner)
            e->corner=Id(int(e->corner)+offset);
}
Segment key(Id a,Id b) { return {std::min(a,b),std::max(a,b)}; }

// Incremental Delaunay in pattern space. Keep sampled contour segments as
// constraints, including concave armholes and narrow slit mouths.
class Triangulation {
    struct Cell { Triangle t; D center; double r2; };
    std::vector<D> points;
    std::vector<Cell> cells;
    Cell cell(Id a, Id b, Id c) const {
        const auto u=points[b]-points[a], v=points[c]-points[a];
        const auto det=2.*cross(u,v);
        if (std::abs(det)<1.e-14) fail("Nearly coincident cut points. Increase the opening.");
        const auto du=glm::dot(u,u), dv=glm::dot(v,v);
        const D d{(v.y*du-u.y*dv)/det,(u.x*dv-v.x*du)/det};
        if (det<0) std::swap(b,c);
        return {{a,b,c},points[a]+d,glm::dot(d,d)};
    }
    void insert(Id id) {
        std::map<Segment,int> boundary;
        std::erase_if(cells,[&](const Cell& c) {
            const auto v=points[id]-c.center;
            if (glm::dot(v,v)>c.r2+1.e-14) return false;
            for (Id i=0;i<3;++i) ++boundary[key(c.t[i],c.t[(i+1)%3])];
            return true;
        });
        for (const auto& [e,n]:boundary)
            if (n==1) cells.push_back(cell(e.first,e.second,id));
    }
    void recover(Id a,Id b) {
        // The interior lattice stays away from edges. Only nearby boundaries
        // normally need flips. A flip never crosses an already sewn segment.
        for (std::size_t pass=0;pass<cells.size();++pass) {
            std::map<Segment,std::pair<Id,Id>> sides;
            bool changed=false;
            for (Id i=0;i<cells.size() && !changed;++i) {
                const auto t=cells[i].t;
                for (Id j=0;j<3;++j) {
                    const Id u=t[j], v=t[(j+1)%3], w=t[(j+2)%3];
                    if (key(u,v)==key(a,b)) return;
                    if (!crosses(points[a],points[b],points[u],points[v])) continue;
                    const auto [it,first]=sides.emplace(key(u,v),std::pair{i,w});
                    if (first) continue;
                    const auto [other,x]=it->second;
                    if (!crosses(points[u],points[v],points[w],points[x]) ||
                        crosses(points[a],points[b],points[w],points[x])) continue;
                    cells[i]=cell(u,w,x);
                    cells[other]=cell(v,w,x);
                    changed=true;
                    break;
                }
            }
            if (!changed) break;
        }
        fail("Could not resolve a narrow edge. Move the cut or reduce mesh spacing.");
    }
public:
    void append(Sheet& sheet,const Panel& panel,Id base,std::span<const Segment> border) {
        const Id count=Id(sheet.points.size())-base;
        points.reserve(count+3);
        cells.reserve(2*count+1);
        for (Id i=0;i<count;++i) points.emplace_back(sheet.points[base+i].local);
        points.insert(points.end(),{D{-32,-16},D{32,-16},D{0,32}});
        cells.push_back(cell(count,count+1,count+2));
        for (Id i=0;i<count;++i) insert(i);
        std::set<Segment> existing;
        for (auto& c:cells) for (Id j=0;j<3;++j) existing.emplace(key(c.t[j],c.t[(j+1)%3]));
        for (auto [a,b]:border) {
            if (!existing.contains(key(a-base,b-base))) recover(a-base,b-base);
        }
        std::vector<bool> used(count);
        for (auto& c:cells) {
            auto [a,b,d]=c.t;
            if (a>=count || b>=count || d>=count) continue;
            if (!solid(V2((points[a]+points[b]+points[d])/3.),panel)) continue;
            used[a]=used[b]=used[d]=true;
            if (panel.back) std::swap(b,d);
            sheet.faces.push_back({a+base,b+base,d+base});
        }
        if (std::ranges::find(used,false)!=used.end()) fail("Isolated point. Check the contour and cutouts.");
    }
};
} // namespace

std::array<V2,2> ends(const Pattern& p,Edge e) {
    const auto& ring=p.panels.at(e.panel).rings.at(e.ring);
    if (e.corner>=ring.size()) fail("Seam refers to a missing edge.");
    return {ring[e.corner],ring[(e.corner+1)%ring.size()]};
}

float Panel::fall(V2 local) const noexcept {
    if (sector==0) return -local.y;
    const float radius=wrap*3.14159265f/sector;
    return glm::length(local-V2(0,radius))-radius;
}
V3 Panel::place(V2 local) const {
    const float theta=yaw*.01745329252f;
    const auto world=[&](V3 v){
        return origin+V3(v.x*std::cos(theta)+v.z*std::sin(theta),v.y,v.z*std::cos(theta)-v.x*std::sin(theta));
    };
    if (guides.empty()) return world(V3(local,0));
    Id k=1;
    while (k+1<guides.size() && local.y<guides[k].y) ++k;
    const auto& a=guides[k-1];
    const auto& b=guides[k];
    const auto f=std::clamp((local.y-a.y)/(b.y-a.y),0.f,1.f);
    const auto lo=glm::mix(a.left,b.left,f),hi=glm::mix(a.right,b.right,f);
    const float s=4*std::clamp((local.x-lo)/(hi-lo),0.f,1.f);
    const Id i=std::min(3U,Id(s));
    const auto sample=[&](Id j){return glm::mix(a.arc[j],b.arc[j],f);};
    const auto u=sample(i),v=sample(i+1);
    const auto m0=i?.5f*(v-sample(i-1)):v-u;
    const auto m1=i<3?.5f*(sample(i+2)-u):v-u;
    const float t=s-float(i);
    auto q=u+(m0+(3.f*(v-u)-2.f*m0-m1+(2.f*(u-v)+m0+m1)*t)*t)*t;
    const auto tangent=[](V3 d){return glm::length(d)>1.e-7f?glm::normalize(d):V3(0);};
    q+=tangent(v-u)*(local.x-glm::mix(lo,hi,s*.25f));
    q+=tangent(glm::mix(a.arc[i],a.arc[i+1],t)-glm::mix(b.arc[i],b.arc[i+1],t))*
        (local.y-glm::mix(a.y,b.y,f));
    return world(q);
}

void validate(const Pattern& p) {
    if (p.slot>=slots.size() || !(p.spacing>=.009f && p.spacing<=.08f) ||
        !(p.height>=.6f && p.height<=3.f) || p.panels.empty() || p.panels.size()>max_panels ||
        p.pins.size()>512 || p.seams.size()>512) fail("Invalid garment size, panel count or mesh spacing.");
    const auto bounded=[](V3 v,float limit) { return glm::all(glm::lessThanEqual(glm::abs(v),V3(limit))); };
    Id corners=0;
    for (const auto& panel:p.panels) {
        const auto& f=panel.fabric;
        if (panel.name.size()>96 || panel.rings.empty() || panel.rings.size()>32 ||
            !bounded(panel.origin,5) || !(std::abs(panel.yaw)<=360 && panel.hoop>=0 && panel.hoop<=1.6f) ||
            !(panel.wrap==0 || (panel.wrap>=.015f && panel.wrap<=2)) || panel.gathers>36 ||
            !(panel.sector==0 || (panel.sector>=.1f && panel.sector<=3.141593f && panel.wrap>0)))
            fail("Invalid panel placement.");
        if (!(panel.binding>=0 && panel.binding<=.1f) || !bounded(panel.thread,1) ||
            glm::any(glm::lessThan(panel.thread,V3(0)))) fail("Invalid edge binding.");
        if (panel.guides.size()==1 || panel.guides.size()>64 || panel.leg<-1 || panel.leg>1 ||
            panel.arm<-1 || panel.arm>1 || panel.finish>=finishes.size())
            fail("Invalid panel guide count or leg.");
        float last=4;
        for (const auto& guide:panel.guides) {
            if (!(std::abs(guide.y)<=3 && guide.y<last-.0001f && guide.left>=-3 && guide.right<=3 &&
                  guide.left+.001f<guide.right)) fail("Invalid cross-section.");
            for (auto v:guide.arc) if (!bounded(v,4)) fail("Invalid guide placement.");
            last=guide.y;
        }
        if (!bounded(f.color,1) || glm::any(glm::lessThan(f.color,V3(0))) || f.weave>=weaves.size() ||
            !bounded(f.lining_color,1) || glm::any(glm::lessThan(f.lining_color,V3(0))) ||
            !((f.weft==-1 || (f.weft>=0 && f.weft<=1)) && f.ease>=-.25f && f.ease<=.4f &&
              f.length_ease>=-.25f && f.length_ease<=.4f &&
              f.crease>=0 && f.crease<=1 && f.lining>=0 && f.lining<=.012f && f.fill>=0 && f.fill<=.08f &&
              f.softness>=0 && f.softness<=1 && (f.quilt==0 || (f.quilt>=.02f && f.quilt<=.6f))) ||
            !(f.thickness>=.0001f && f.thickness<=.025f && f.stretch>=0 && f.stretch<=1 &&
              f.bend>=0 && f.bend<=1 && f.density>=20 && f.density<=1500 && f.damping>=0 &&
              f.damping<=1 && f.recovery>=0 && f.recovery<=1 &&
              f.repeat>=.01f && f.repeat<=3 && f.roughness>=.1f && f.roughness<=1) ||
            (!f.print.empty() && f.print.size()!=max_tile*max_tile*3) ||
            (f.weave==5 && f.print.empty())) fail("Invalid cloth material or missing print.");
        std::vector<std::array<V2,2>> segments;
        for (const auto& r:panel.rings) {
            if (r.size()<3 || r.size()>256 || (corners+=Id(r.size()))>1024) fail("Use 3 to 256 points per contour.");
            auto a=r.back();
            double area=0;
            for (auto b:r) {
                if (!bounded(V3(b,0),3.f) || glm::length(b-a)<.001f) fail("Leave at least 1 mm between corners.");
                segments.push_back({a,b});
                area+=cross(a,b);
                a=b;
            }
            if (std::abs(area)<.00001) fail("The cut has no usable area.");
        }
        for (std::size_t i=0;i<segments.size();++i) {
            const auto [a,b]=segments[i];
            for (std::size_t j=i+1;j<segments.size();++j) {
                const auto [c,d]=segments[j];
                if (b==c || d==a) {
                    if (b==c ? distance2(a,c,d)<1.e-10f || distance2(d,a,b)<1.e-10f :
                              distance2(c,a,b)<1.e-10f || distance2(b,c,d)<1.e-10f)
                        fail("Overlapping contour edges.");
                    continue;
                }
                if (crosses(a,b,c,d) || std::min({distance2(a,c,d),distance2(b,c,d),
                    distance2(c,a,b),distance2(d,a,b)})<1.e-8f) fail("Cut edges intersect or touch.");
            }
        }
        for (Id i=1;i<panel.rings.size();++i) {
            const auto a=panel.rings[i][0];
            if (!inside(a,panel.rings[0])) fail("The cutout must stay within the panel.");
            for (Id j=1;j<panel.rings.size();++j)
                if (j!=i && inside(a,panel.rings[j])) fail("Nested cutouts are not fabric.");
        }
    }
    std::set<Edge> assigned;
    for (auto s:p.seams) for (auto e:{s.a,s.b}) {
        (void)ends(p,e);
        if (!assigned.insert(e).second) fail("An edge can only belong to one seam.");
    }
    for (auto& pin:p.pins)
        if (pin.panel>=p.panels.size() || !bounded(V3(pin.local,0),3) || !bounded(pin.target,6))
            fail("Invalid pin.");
}

void unpick(Pattern& p, Edge e) {
    std::erase_if(p.seams,[&](const Seam& s){return s.a==e || s.b==e;});
}
void flare(Panel& panel,float ratio) {
    if (panel.sector>0) {
        // Preserve waist circumference and skirt length as the sweep changes.
        const auto next=std::clamp(panel.sector*ratio,.1f,3.14159265f);
        const auto r=panel.wrap*3.14159265f/panel.sector,s=panel.wrap*3.14159265f/next;
        for (auto& ring:panel.rings) for (auto& point:ring) {
            const auto angle=std::atan2(point.x,r-point.y)*next/panel.sector;
            point=V2(0,s)+(s+panel.fall(point))*V2(std::sin(angle),-std::cos(angle));
        }
        panel.sector=next;
        return;
    }
    const auto& rim=panel.rings.at(0);
    const auto [lo,hi]=std::ranges::minmax_element(rim,{},&V2::y);
    const float height=hi->y-lo->y;
    if (height<.001f) fail("Panel has no height.");
    for (auto& ring:panel.rings) for (auto& point:ring) {
        const float t=(hi->y-point.y)/height;
        point.x*=glm::mix(1.f,ratio,t);
    }
}
void sew(Pattern& p, Edge a, Edge b, bool reverse) {
    if (a==b) fail("Pick two different edges.");
    (void)ends(p,a);
    (void)ends(p,b);
    unpick(p,a);
    unpick(p,b);
    p.seams.push_back({a,b,reverse});
}
void insert_corner(Pattern& p,Edge e,V2 pos) {
    (void)ends(p,e);
    auto& r=p.panels[e.panel].rings[e.ring];
    // Only the edited edge is opened. All unrelated seam identities survive.
    unpick(p,e);
    shift(p,e,1);
    r.insert(r.begin()+e.corner+1,pos);
}
void remove_corner(Pattern& p,Edge e) {
    (void)ends(p,e);
    auto& r=p.panels[e.panel].rings[e.ring];
    if (r.size()<=3) fail("A contour needs at least three points.");
    unpick(p,e);
    unpick(p,{e.panel,e.ring,(e.corner+Id(r.size())-1)%Id(r.size())});
    shift(p,e,-1);
    r.erase(r.begin()+e.corner);
}
void remove_ring(Pattern& p,Edge e) {
    (void)ends(p,e);
    if (!e.ring && p.panels.size()==1) fail("Keep at least one panel.");
    const auto match=[&](Edge a){return a.panel==e.panel && (!e.ring || a.ring==e.ring);};
    std::erase_if(p.seams,[&](const Seam& s){return match(s.a) || match(s.b);});
    for (auto& s:p.seams) for (auto* a:{&s.a,&s.b}) {
        if (e.ring && a->panel==e.panel && a->ring>e.ring) --a->ring;
        if (!e.ring && a->panel>e.panel) --a->panel;
    }
    if (e.ring) {
        auto& rings=p.panels[e.panel].rings;
        rings.erase(rings.begin()+e.ring);
    } else {
        p.panels.erase(p.panels.begin()+e.panel);
        std::erase_if(p.pins,[&](auto pin){return pin.panel==e.panel;});
        for (auto& pin:p.pins) if (pin.panel>e.panel) --pin.panel;
    }
}
void slash(Pattern& p,Edge e,V2 start,V2 tip,float opening) {
    const auto [a,b]=ends(p,e);
    const auto tangent=glm::normalize(b-a);
    const float half=opening*.5f;
    const auto d=glm::dot(start-a,tangent);
    if (!(half>=.0005f && d>half+.001f && d<glm::length(b-a)-half-.001f) ||
        !solid(tip,p.panels[e.panel])) fail("Start away from corners and end the slit inside fabric.");
    auto& r=p.panels[e.panel].rings[e.ring];
    unpick(p,e);
    shift(p,e,3);
    r.insert(r.begin()+e.corner+1,{a+tangent*(d-half),tip,a+tangent*(d+half)});
}

Sheet cut(const Pattern& p) {
    validate(p);
    Sheet out;
    std::map<Edge,Id> divisions;
    std::map<Edge,std::vector<Id>> stitches;
    edges(p,[&](Edge e) {
        const auto [a,b]=ends(p,e);
        divisions[e]=std::max(1U,Id(std::round(glm::length(b-a)/p.spacing)));
    });
    for (auto seam:p.seams)
        divisions[seam.a]=divisions[seam.b]=std::max(divisions[seam.a],divisions[seam.b]);
    for (Id i=0;i<p.panels.size();++i) {
        const auto& panel=p.panels[i];
        const Id base=Id(out.points.size());
        const auto add=[&](V2 local) {
            if (out.points.size()>=max_points) fail("Too many particles. Increase mesh spacing.");
            const Id id=Id(out.points.size());
            out.points.push_back({local,i,id});
            if (!panel.guides.empty()) {
                const auto pos=panel.place(local);
                if (!(glm::length(pos)<9)) fail("Move the panel closer to the body.");
                out.positions.push_back(pos);
                return id;
            }
            float r=panel.wrap;
            const float angle=panel.yaw*.01745329252f;
            if (panel.sector>0) {
                // Fold the actual annular cut around the hip for the initial
                // placement. The solver uses only planar rest lengths from here.
                const float ratio=3.14159265f/panel.sector;
                const auto azimuth=std::atan2(local.x,ratio*r-local.y)*ratio;
                const float fall=panel.fall(local);
                const float slope=std::min(.36f,.88f/ratio);
                const float amplitude=panel.gathers?.057f*std::cos(2.f*panel.gathers*azimuth):0.f;
                const float radial=r+(slope+amplitude)*fall;
                const float phi=(panel.back ? 3.14159265f-azimuth:azimuth)+angle;
                out.positions.push_back(panel.origin+V3(radial*std::sin(phi),
                    -std::sqrt(1.f-slope*slope)*fall,radial*std::cos(phi)));
                return id;
            }
            if (r>0) {
                // A flared panel needs a larger initial radius near the hem.
                // Otherwise the sides fold through the back before sewing.
                const auto& rim=panel.rings[0];
                auto a=rim.back();
                for (auto b:rim) {
                    if (std::min(a.y,b.y)<=local.y && local.y<=std::max(a.y,b.y) && a.y!=b.y)
                        r=std::max(r,std::abs(glm::mix(a.x,b.x,(local.y-a.y)/(b.y-a.y)))/1.5707963f);
                    a=b;
                }
            }
            const float x=r>0 ? r*std::sin(local.x/r) : local.x;
            const float z=r>0 ? r*std::cos(local.x/r)*(panel.back?-1.f:1.f) : 0.f;
            out.positions.push_back(panel.origin+V3(x*std::cos(angle)+z*std::sin(angle),
                local.y,z*std::cos(angle)-x*std::sin(angle)));
            return id;
        };
        std::vector<Segment> border;
        for (Id j=0;j<panel.rings.size();++j) {
            const auto& ring=panel.rings[j];
            const auto first=Id(out.points.size());
            for (Id k=0;k<ring.size();++k) {
                const Edge e{i,j,k};
                const auto [a,b]=ends(p,e);
                auto& path=stitches[e];
                const Id n=divisions.at(e);
                for (Id l=0;l<n;++l) path.push_back(add(glm::mix(a,b,float(l)/float(n))));
                path.push_back(k+1==ring.size()?first:Id(out.points.size()));
                for (Id l=0;l<n;++l) border.emplace_back(path[l],path[l+1]);
            }
        }
        V2 lo(4),hi(-4);
        for (auto v:panel.rings.front()) { lo=glm::min(lo,v); hi=glm::max(hi,v); }
        const auto step=p.spacing;
        if ((hi.x-lo.x)*(hi.y-lo.y)>step*step*50000) fail("Increase mesh spacing for this panel.");
        // Preserve the incremental coordinates of saved cuts. Bound each
        // scan separately, allowing one extra sample for accumulated rounding.
        const float dy=.8660254f*step;
        const Id rows=Id(std::ceil((hi.y-lo.y)/dy))+1;
        const Id cols=Id(std::ceil((hi.x-lo.x)/step))+1;
        float y=lo.y+.8f*step;
        for (Id row=0;row<rows;++row,y+=dy) {
            if (y>=hi.y) break;
            float x=lo.x+((row%2)?.3f:.8f)*step;
            for (Id col=0;col<cols;++col,x+=step) {
                if (x>=hi.x) break;
                const V2 v{x,y};
                if (!solid(v,panel)) continue;
                bool near_edge=false;
                for (auto& ring:panel.rings) {
                    auto a=ring.back();
                    for (auto b:ring) {
                        if (distance2(v,a,b)<.44f*step*step) { near_edge=true; break; }
                        a=b;
                    }
                }
                if (!near_edge) add(v);
            }
        }
        Triangulation{}.append(out,panel,base,border);
    }
    const auto root=[&](Id v) {
        while (out.points[v].weld!=v) v=out.points[v].weld;
        return v;
    };
    for (auto seam:p.seams) {
        const auto& a=stitches.at(seam.a);
        const auto& b=stitches.at(seam.b);
        for (Id i=0;i<a.size();++i) {
            const Id x=root(a[i]), y=root(b[seam.reverse?b.size()-1-i:i]);
            out.points[std::max(x,y)].weld=std::min(x,y);
        }
    }
    for (auto& v:out.points) v.weld=root(v.weld);
    for (const auto& t:out.faces) for (Id i=0;i<3;++i)
        if (out.points[t[i]].weld==out.points[t[(i+1)%3]].weld)
            fail("This seam collapses a triangle. Reverse it or separate the edges.");
    return out;
}
} // namespace nane::tailoring
