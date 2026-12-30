#include "tailoring_atlas.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace nane::tailoring {
bool has_footwear(const Pattern& p) {
    return p.formed && std::ranges::any_of(p.panels,[](const Panel& panel){return panel.forepart!=0;});
}

bool has_details(const Pattern& p) {
    return has_footwear(p) || std::ranges::any_of(p.panels,[](const Panel& panel){
        return panel.fringe>0 && !panel.guides.empty();
    });
}

namespace {
using SurfaceKind=TrimSurface;
constexpr float tau=2*std::numbers::pi_v<float>;
V3 unit(V3 v,V3 fallback) {
    return glm::dot(v,v)>1.e-15f?glm::normalize(v):fallback;
}
V3 perpendicular(V3 n) {
    return unit(glm::cross(n,std::abs(n.y)<.8f?V3(0,1,0):V3(0,0,1)),{1,0,0});
}

struct Anchor {
    V3 p,n;
    Id source;
    CookedSkinVertex skin;
    Anchor lift(float d) const {auto a=*this;a.p+=n*d;return a;}
};
struct Builder {
    GarmentDetails result;
    bool compact{};
    Id mark() const {return Id(result.vertices.size());}
    void vertex(const Anchor& a,V3 n,V3 tangent,SurfaceKind kind,float u,float v,float sign=1) {
        const auto t=unit(tangent-glm::dot(n,tangent)*n,perpendicular(n));
        const V2 uv=kind==SurfaceKind::fringe?V2(u,v):V2{1-shoe_strip+shoe_strip*(.06f+.88f*u),(float(kind)+.06f+.88f*v)/float(SurfaceKind::count)};
        result.vertices.push_back({a.p,n,t,uv,a.source,a.skin,kind,sign});
    }
    void tri(Id a,Id b,Id c) {
        const auto& v=result.vertices;
        const auto n=glm::cross(v[b].p-v[a].p,v[c].p-v[a].p);
        if (glm::dot(n,n)<1.e-24f) return;
        if (glm::dot(n,v[a].n+v[b].n+v[c].n)<0) std::swap(b,c);
        result.faces.push_back({a,b,c});
    }
    void bridge(Id a,Id b,Id sides) {
        for (Id i=0;i<sides;++i) {
            tri(a+i,b+i,a+i+1);
            tri(b+i,b+i+1,a+i+1);
        }
    }
    // A transported cross section avoids a twist on the return side of a loop.
    void cord(std::span<const Anchor> path,float r,SurfaceKind kind=SurfaceKind::cord) {
        const Id sides=compact?5:8;
        auto axis=path.front().n;
        for (Id j=0;j<path.size();++j) {
            const auto& a=path[j];
            const auto t=unit(path[std::min(j+1,Id(path.size()-1))].p-path[j?j-1:0].p,perpendicular(a.n));
            axis=unit(axis-glm::dot(t,axis)*t,perpendicular(t));
            const auto side=glm::cross(t,axis);
            const Id start=mark();
            for (Id i=0;i<=sides;++i) {
                const float u=float(i)/sides;
                const auto n=axis*std::cos(tau*u)+side*std::sin(tau*u);
                auto b=a;b.p+=r*n;
                vertex(b,n,glm::cross(t,n),kind,u,float(j)/float(path.size()-1));
            }
            if (j) bridge(start-sides-1,start,sides);
            if (kind==SurfaceKind::brass && j+1==path.size()) {
                const auto cap=mark();
                for (Id i=0;i<sides;++i) {
                    auto point=a;point.p=result.vertices[start+i].p;
                    const float phi=tau*float(i)/sides;
                    vertex(point,t,axis,kind,.5f+.25f*std::cos(phi),.5f+.25f*std::sin(phi));
                }
                for (Id i=1;i+1<sides;++i) tri(cap,cap+i,cap+i+1);
            }
        }
    }
    // Rolled rim with a recessed inner wall. The cord ends disappear into the bore.
    void ring(const Anchor& a,V3 right,float radius,float bore,float mm) {
        const Id sides=compact?8:12;
        right=unit(right-a.n*glm::dot(right,a.n),perpendicular(a.n));
        const auto up=glm::cross(a.n,right);
        const std::array<V3,5> profile{V3(radius,-.6f,.97f),{radius,.62f,.78f},
            {glm::mix(bore,radius,.67f),1.32f,.18f},{bore,1.1f,-.47f},{bore,-1.5f,-.95f}};
        for (Id k=0;k<profile.size();++k) {
            const auto q=profile[k];
            const auto start=mark();
            for (Id i=0;i<=sides;++i) {
                const float u=float(i)/sides;
                const auto ray=right*std::cos(tau*u)+up*std::sin(tau*u);
                auto b=a.lift(q.y*mm);b.p+=q.x*ray;
                vertex(b,glm::normalize(q.z*ray+std::sqrt(1-q.z*q.z)*a.n),glm::cross(a.n,ray),
                       SurfaceKind::brass,u,float(k)/4);
            }
            if (k) bridge(start-sides-1,start,sides);
        }
    }
};

// A cut yarn takes its colour from the actual cloth at its attachment.
// Build only on real free boundary segments, so a recut or a hole cannot
// leave a bridge of suspended tassels across the opening.
void fringe(Builder& b,const Pattern& p,const Sheet& s,const ClothShell& shell,const Skin& skin,float mm) {
    const Id begin=b.mark();
    for (Id k=0;k<p.panels.size();++k) {
        const auto& panel=p.panels[k];
        if (panel.fringe<=0 || panel.guides.empty()) continue;
        const float y=panel.guides.back().y;
        const auto tile=atlas_tile(p,k);
        for (Id j=2*Id(s.points.size());j+3<shell.source.size();j+=4) {
            Id a=shell.source[j],c=shell.source[j+1];
            if (s.points[a].panel!=k) continue;
            if (std::abs(s.points[a].local.y-y)>.00001f || std::abs(s.points[c].local.y-y)>.00001f) continue;
            if (s.points[a].local.x>s.points[c].local.x) std::swap(a,c);
            const auto edge=shell.positions[c]-shell.positions[a];
            const float width=glm::length(edge);
            if (!(width>.1f*mm && width<8.f)) continue;
            const auto axis=edge/width;
            const float cut=std::abs(s.points[c].local.x-s.points[a].local.x);
            const auto count=Id(std::clamp(std::round(cut/(5.5f*mm)),1.f,16.f));
            for (Id i=0;i<count;++i) {
                const float u=(float(i)+.5f)/count;
                const auto local=glm::mix(s.points[a].local,s.points[c].local,u);
                const auto n=unit(glm::mix(shell.normals[a],shell.normals[c],u),{0,0,1});
                const auto down=unit(glm::cross(axis,n),{0,-1,0});
                const auto dir=unit(.58f*down+V3(0,-.42f,0),down);
                const float phase=local.x/mm;
                const float length=panel.fringe*(.95f+.055f*std::sin(2.73f*phase));
                const float r=std::min(1.78f*mm,.36f*width/count);
                const auto root=glm::mix(shell.positions[a],shell.positions[c],u)-.6f*r*n;
                // Use the same anchor for the skin and the two corrective
                // morph planes so a knot follows its hem after capture.
                const Id anchor=u<.5f?a:c;
                std::array<Anchor,8> path;
                for (Id l=0;l<path.size();++l) {
                    const float t=float(l)/float(path.size()-1);
                    const auto drift=axis*(.075f*std::sin(phase)+.043f*std::sin(phase+6*t))+
                        n*(.08f*std::cos(phase*.77f)+.04f*std::sin(11*t+phase));
                    path[l]={root-r*dir+length*t*(dir+drift),n,anchor,skin[anchor]};
                }
                const Id start=b.mark();
                b.cord(path,r,SurfaceKind::fringe);
                for (Id l=start;l<b.mark();++l) {
                    auto& v=b.result.vertices[l];
                    const auto uv=local+V2((v.uv.x-.5f)*2*r,mm*(.5f+9*v.uv.y));
                    v.uv=tile.uv(glm::clamp(uv,tile.lo,tile.hi));
                }
                if (b.mark()-begin>250000)
                    throw std::runtime_error("Too many tassels. Shorten the fringed edge.");
            }
        }
    }
}

// Locate attachments on the fitted, unposed skin, including hand-sculpted cuts.
// The solver only knows the flexible shell. Hardware is added after contact.
struct Quarter {
    const Panel& panel;
    const Sheet& s;
    const ClothShell& shell;
    const Skin& skin;
    std::vector<Triangle> faces;
    std::vector<float> distance;
    Quarter(const Panel& piece,Id index,const Sheet& sheet,const ClothShell& outer,const Skin& weights)
        : panel(piece),s(sheet),shell(outer),skin(weights) {
        for (auto t:s.faces) if (s.points[t[0]].panel==index) faces.push_back(t);
        const auto& g=panel.guides;
        distance.resize(g.size()-1);
        for (Id i=1;i<distance.size();++i) distance[i]=distance[i-1]+glm::length(g[i].arc.back()-g[i-1].arc.back());
    }
    Anchor sample(float along,float width) const {
        Id k=1;
        while (k+1<distance.size() && along>distance[k]) ++k;
        const auto& a=panel.guides[k-1];
        const auto& b=panel.guides[k];
        const float t=glm::clamp((along-distance[k-1])/std::max(1.e-7f,distance[k]-distance[k-1]),0.f,1.f);
        // Invert distance along a transverse section of the last. Flat pattern
        // widths change dramatically from the shaft to the vamp.
        float fraction=0;
        for (Id i=4;i>0 && width>0;--i) {
            const float len=glm::length(glm::mix(a.arc[i]-a.arc[i-1],b.arc[i]-b.arc[i-1],t));
            fraction+=.25f*std::min(1.f,width/std::max(1.e-7f,len));
            width-=len;
        }
        const auto x=glm::mix(V2(a.right,a.left),V2(b.right,b.left),t);
        const V2 p{glm::mix(x.x,x.y,fraction),glm::mix(a.y,b.y,t)};
        const auto cross=[](V2 l,V2 r){return l.x*r.y-l.y*r.x;};
        float best=-1.e9f;
        Triangle hit{};
        V3 w{};
        for (auto f:faces) {
            const auto origin=s.points[f[0]].local;
            const auto u=s.points[f[1]].local-origin,v=s.points[f[2]].local-origin;
            const auto area=cross(u,v);
            if (std::abs(area)<1.e-12f) continue;
            const auto y=cross(p-origin,v)/area,z=cross(u,p-origin)/area;
            const auto d=std::min({1-y-z,y,z});
            if (d>best) {best=d;hit=f;w=V3(1-y-z,y,z);}
            if (d>=-.0001f) break;
        }
        if (best==-1.e9f) throw std::runtime_error("Missing triangles on the lacing panel.");
        w=glm::max(w,V3(0));w/=w.x+w.y+w.z;
        const auto blend=[&](const auto& values){return values[hit[0]]*w.x+values[hit[1]]*w.y+values[hit[2]]*w.z;};
        return {blend(shell.positions),unit(blend(shell.normals),{0,0,1}),
            hit[w.x>w.y?(w.x>w.z?0:2):(w.y>w.z?1:2)],interpolate_skin(skin,hit,w)};
    }
};

struct Lacing {
    Builder& build;
    const Quarter& left;
    const Quarter& right;
    const Footwear& f;
    float mm;
    Anchor surface(float y,float x) const {
        return (x<0?left:right).sample(y,std::abs(x));
    }
    // Turn the padded tongue back into the opening. Only the top extends
    // beyond the guide, with its skin and transverse curve sampled at the rim.
    void tongue(float half) {
        const Id columns=f.compact?8:14;
        const std::array<V2,7> lip{{{-3,-2},{-3,8},{-2,14},{.8f,16},{3,15},{4,9},{1,0}}};
        const float reach=std::min(1.f,.43f+f.cuff/44.f);
        for (Id j=0;j<lip.size();++j) {
            const auto start=build.mark();
            const auto edge=lip[std::min(j+1,6u)]-lip[j?j-1:0];
            for (Id i=0;i<=columns;++i) {
                const auto u=float(i)/columns;
                const float x=(2*u-1)*(half+5*mm);
                auto a=surface(0,x);
                const auto up=unit(a.p-surface(mm*7,x).p,{0,1,0});
                const auto side=unit(glm::cross(up,a.n),{1,0,0});
                const float round=glm::smoothstep(.60f,1.f,std::abs(2*u-1));
                a.p+=mm*(a.n*(lip[j].x*(1-.74f*round))+
                          up*(lip[j].y*reach*(1-.4f*round)-3*round));
                const auto normal=unit(-edge.y*a.n+edge.x*up,a.n);
                build.vertex(a,normal,side,SurfaceKind::tongue,u,.06f*float(j)/6,-1.f);
            }
            if (j) build.bridge(start-columns-1,start,columns);
        }
    }
    void make() {
        const float radius=.5f*f.cord*mm;
        const float half=.5f*f.spread*mm;
        const float flange=mm*std::max(.5f*f.eyelet,.5f*f.cord+1.45f);
        const float start=std::max(flange+6*mm,14*mm);
        const float end=std::min(left.distance.back(),right.distance.back())*f.reach*.01f;
        if (end<=start+5*mm) return;
        const float step=(end-start)/float(f.pairs-1);
        const auto spread=[&](float y){return half*(1.f+.13f*glm::smoothstep(start,end,y));};
        const float height=3.4f*mm;
        tongue(half);
        // Skived edges taper into the upper. Narrow dedicated UV bands keep
        // stitching aligned through all measurement changes.
        for (int strip=-1;strip<=1;++strip) {
            const auto kind=strip?SurfaceKind::facing:SurfaceKind::tongue;
            const Id slices=std::min(60u,Id(2+std::ceil(end/((f.compact?14:7)*mm))));
            for (Id j=0;j<=slices;++j) {
                const auto first=build.mark();
                const float v=float(j)/slices;
                const float y=glm::mix(1.f*mm,std::min(left.distance.back(),end+flange+8*mm),v);
                const float w=spread(y);
                const auto edge=flange+4*mm;
                const Id columns=f.compact?4:8;
                std::array<Anchor,9> row;
                for (Id i=0;i<=columns;++i) {
                    const float u=float(i)/columns;
                    const float a=2*u-1;
                    const float taper=glm::smoothstep(.72f,1.f,std::abs(a));
                    const float cap=glm::smoothstep(.93f,1.f,v);
                    const auto x=strip?float(strip)*(w+a*edge):a*w;
                    const float offset=strip?height-.45f*mm*a*a:2.2f*mm-1.9f*mm*a*a;
                    row[i]=surface(y,x).lift(glm::mix(offset,-.65f*mm,std::max(taper,cap)));
                }
                for (Id i=0;i<=columns;++i) {
                    const auto t=unit(row[std::min(i+1,columns)].p-row[i?i-1:0].p,{1,0,0});
                    const auto n=unit(row[i].n-glm::dot(t,row[i].n)*t,row[i].n);
                    build.vertex(row[i],n,t,kind,float(i)/columns,strip?v:.06f+.94f*v,strip<0?1.f:-1.f);
                }
                if (j) build.bridge(first-columns-1,first,columns);
            }
        }
        for (Id j=0;j<f.pairs;++j) {
            const float y=start+j*step;
            for (const float side:{-1.f,1.f}) {
                auto a=surface(y,side*spread(y)).lift(height);
                build.ring(a,{1,0,0},std::min(flange,.46f*step),std::min(radius+.3f*mm,.32f*step),mm);
            }
        }
        const auto strand=[&](float a,float b,float side,bool over) {
            std::array<Anchor,13> samples;
            auto path=std::span(samples).first(f.compact?7:13);
            for (Id i=0;i<path.size();++i) {
                const float u=float(i)/float(path.size()-1);
                const float y=glm::mix(a,b,u);
                const float x=side*(1-2*u)*spread(y);
                const float arc=4*u*(1-u);
                const auto level=height+radius+mm*(1.2f-1.65f*arc)+(over?2.4f*radius*arc:0.f);
                auto q=surface(y,x).lift(level);
                // Allow the string to bridge a concave bend at the ankle.
                path[i]=q;
            }
            for (Id i=1;i+1<path.size();++i) {
                const auto mid=.5f*(path[i-1].p+path[i+1].p);
                path[i].p+=path[i].n*std::max(0.f,glm::dot(path[i].n,mid-path[i].p));
            }
            for (const Id i:{0u,Id(path.size()-1)}) path[i]=path[i].lift(-radius-2.9f*mm);
            build.cord(path,radius);
        };
        strand(end,end,1,false);
        for (Id j=1;j<f.pairs;++j) {
            const float y=start+step*j;
            if (f.lacing==1) {
                strand(y,y-step,-1,j%2==0);
                strand(y,y-step,1,j%2!=0);
            } else strand(y-step,y-step,1,false);
        }
        if (f.tie) bow(start,half,height,radius);
    }
    void bow(float start,float half,float height,float r) {
        auto root=surface(start,0).lift(height+4*r+2*mm);
        const auto rightward=unit(surface(start,half).p-surface(start,-half).p,{1,0,0});
        const auto down=unit(glm::cross(rightward,root.n),{0,-1,0});
        const auto offset=[&](V3 p){auto a=root;a.p+=mm*(rightward*p.x+down*p.y+root.n*p.z);return a;};
        for (const float s:{-1.f,1.f}) {
            std::array<Anchor,7> tie;
            for (Id j=0;j<tie.size();++j) {
                const float u=float(j)/float(tie.size()-1);
                auto a=surface(start,s*half*(1-u));
                a=a.lift(height+glm::mix(-mm,4*r+2*mm,std::sqrt(u)));
                a.p-=down*(mm*4.f*std::sin(.5f*tau*u));tie[j]=a;
            }
            build.cord(tie,r);
            std::array<Anchor,19> loop;
            for (Id j=0;j<loop.size();++j) {
                const float angle=tau*float(j)/float(loop.size()-1);
                const float x=(1-std::cos(angle))*(17.f+s);
                loop[j]=offset({s*(x+2),8*std::sin(angle)+x*(.17f+s*.13f),.19f*x+s*2*std::sin(angle)});
            }
            build.cord(loop,r);
            std::array<Anchor,12> tail;
            for (Id j=0;j<tail.size();++j) {
                const float u=float(j)/float(tail.size()-1);
                const float y=(49-7*s)*u;
                const float x=s*(25*std::sin(2.2f*u)+6*u);
                const auto a=surface(start+y*mm,x*mm).lift(height+3*r+3*mm);
                tail[j]=offset({x,y,6*std::sin(3.5f*u)});
                tail[j].p=glm::mix(tail[j].p,a.p,u*.87f);
                tail[j].skin=a.skin;tail[j].source=a.source;
            }
            build.cord(tail,r);
            auto tip=tail.back();
            tip.p+=9*mm*unit(tip.p-tail[tail.size()-2].p,down);
            build.cord(std::array{tail.back(),tip},r*1.09f,SurfaceKind::brass);
        }
        std::array<Anchor,17> knot;
        for (Id i=0;i<knot.size();++i) {
            const float a=tau*float(i)/16;
            knot[i]=offset(V3(1.2f*std::sin(a),1.55f*std::sin(a),1.6f*std::cos(a))*r/mm);
        }
        build.cord(knot,1.15f*r);
    }
};

// Sweep trim over the actual sewn boundary. Adjacent quarters share welded
// positions and normals, including when one side was sculpted in isolation.
void trim(Builder& b,const Pattern& p,const Sheet& s,const ClothShell& shell,const Skin& skin,float mm) {
    const auto& f=p.footwear;
    const V3 up{0,1,0};
    for (Id k=0;k<p.panels.size();++k) {
        const auto& panel=p.panels[k];
        const bool cuff=!panel.sole;
        if (!panel.leg || panel.guides.empty() || (cuff?f.cuff:f.welt)<=0) continue;
        std::vector<Id> edge;
        for (Id i=0;i<s.points.size();++i) {
            const auto& q=s.points[i];
            if (q.panel==k && std::abs(q.local.y-panel.guides.front().y)<.00001f) edge.push_back(i);
        }
        if (edge.size()<2) continue;
        std::ranges::sort(edge,{},[&](Id i){return s.points[i].local.x;});
        const auto kind=cuff?SurfaceKind::cuff:SurfaceKind::welt;
        float total=0;
        std::vector<float> run(edge.size());
        for (Id j=1;j<edge.size();++j) {
            total+=glm::length(shell.positions[edge[j]]-shell.positions[edge[j-1]]);
            run[j]=total;
        }
        if (total<.0001f) continue;
        const float height=cuff?f.cuff:1.6f*f.welt;
        const float width=cuff?std::min(9.f,height*.35f):f.welt;
        constexpr std::array<V2,9> roll{{{-.36f,-.23f},{-.20f,.02f},{.25f,.12f},{.74f,.08f},
            {1,-.13f},{.99f,-.64f},{.8f,-.85f},{.4f,-.96f},{-.18f,-1}}};
        constexpr std::array<V2,9> rim{{{-.55f,.75f},{.04f,.75f},{.24f,.46f},{.7f,.40f},
            {1,.24f},{1,-.10f},{.91f,-.24f},{.56f,-.40f},{-.6f,-.55f}}};
        const auto& profile=cuff?roll:rim;
        for (Id j=0;j<edge.size();++j) {
            const auto id=edge[j];
            const auto radial=unit(shell.normals[id]*V3(1,0,1),{1,0,0});
            const auto dir=unit(shell.positions[edge[std::min(j+1,Id(edge.size()-1))]]-
                                shell.positions[edge[j?j-1:0]],perpendicular(radial));
            const auto start=b.mark();
            const float fade=cuff && panel.forepart && f.lacing?
                glm::smoothstep((.5f*f.spread+4)*mm,(.5f*f.spread+20)*mm,total-run[j]):1.f;
            for (Id i=0;i<profile.size();++i) {
                const auto point=profile[i];
                const auto tangent=(profile[std::min(i+1,8u)]-profile[i?i-1:0])*V2(width,height);
                const auto n=unit(-radial*tangent.y+up*tangent.x,radial);
                const auto offset=radial*(width*point.x*fade-(1-fade)*.7f)+up*(height*point.y*fade-(1-fade)*1.5f);
                const Anchor a{shell.positions[id]+mm*offset,n,id,skin[id]};
                const float sign=glm::dot(glm::cross(n,dir),radial*tangent.x+up*tangent.y)>0?1.f:-1.f;
                b.vertex(a,n,dir,kind,run[j]/total,float(i)/8,sign);
            }
            if (j) b.bridge(start-9,start,8);
            if (!fade) break;
        }
    }
}

struct Tread {
    Builder& build;
    const Footwear& f;
    const Sheet& sheet;
    const ClothShell& shell;
    const Skin& skin;
    float mm;
    std::vector<std::array<V3,2>> outline;
    V3 origin{},across{},forward{};
    float length{};
    std::vector<Triangle> contact{};
    void make(const Pattern& p,int leg) {
        V3 toe{},heel{};
        Id fronts=0,backs=0;
        for (Id k=0;k<p.panels.size();++k) {
            const auto& panel=p.panels[k];
            if (!panel.sole || panel.leg!=leg || panel.guides.size()<4) continue;
            // A freehand recut can cross a guide without placing a single
            // vertex on it. Slice the fitted triangles at the floor break.
            const auto floor=panel.guides[2].y;
            float lo=4,hi=-4;
            V3 first{},last{};
            for (auto t:sheet.faces) {
                if (sheet.points[t[0]].panel!=k) continue;
                if (std::ranges::any_of(t,[&](Id i){return sheet.points[i].local.y<floor-.00001f;}))
                    contact.push_back(t);
                std::array<V3,2> line{};
                Id n=0;
                for (Id j=0;j<3;++j) {
                    const auto a=t[j],b=t[(j+1)%3];
                    const auto p0=sheet.points[a].local,p1=sheet.points[b].local;
                    if ((p0.y<floor-.00001f)==(p1.y<floor-.00001f)) continue;
                    const float u=glm::clamp((floor-p0.y)/(p1.y-p0.y),0.f,1.f);
                    const auto point=glm::mix(shell.positions[a],shell.positions[b],u);
                    const auto x=glm::mix(p0.x,p1.x,u);
                    if (x<lo) {lo=x;first=point;}
                    if (x>hi) {hi=x;last=point;}
                    line[n++]=point; // A triangle has zero or two sign changes.
                }
                if (n==2 && line[0]!=line[1]) outline.push_back(line);
            }
            if (hi<=lo) continue;
            if (panel.forepart) {toe+=last;++fronts;}
            else {heel+=first;++backs;}
        }
        if (!fronts || !backs) return;
        origin=heel/float(backs);
        forward=toe/float(fronts)-origin;forward.y=0;
        length=glm::length(forward);
        if (length<70*mm) return;
        forward/=length;across={forward.z,0,-forward.x};
        if (contact.empty()) return;
        const bool chevron=f.tread==1;
        const float splitRow=std::round(.30f*f.rows);
        // Reserve the arch before distributing the blocks to preserve
        // the requested number of rows on both tread layouts.
        const float waist=chevron?std::min(28.f*mm,.093f*length):0.f;
        const float pitch=(length-waist)/f.rows;
        for (Id row=0;row<f.rows;++row) {
            const float center=pitch*(row+.5f)+(row>=splitRow?waist:0.f);
            const float gap=std::min(f.gap*mm,.35f*pitch);
            const float run=pitch-gap;
            for (const float side:{-1.f,1.f}) {
                const float split=chevron?.53f:((row%2)?.65f:.42f);
                // Opposed heel and toe edges for braking and push-off.
                for (const bool outer:{false,true}) {
                    const float slope=chevron?run*.42f:side*run*.09f;
                    const float x0=outer?split:0,x1=outer?1.f:split;
                    const float back=center-.5f*run;
                    const auto corner=[&](float x,float y,float dir) {
                        const float slopeSign=chevron?glm::clamp(float(row)+y-splitRow,-1.f,1.f):1.f;
                        const float z=glm::clamp(back+y*run+slope*slopeSign*(.5f-x),.11f*pitch,length-.11f*pitch);
                        const auto edge=section(z,side);
                        const float width=std::max(0.f,side*edge.x);
                        const float inset=dir*std::min(gap*.5f,width*.09f);
                        return V2(side*(x*width+inset),z);
                    };
                    const std::array<V2,4> corners{corner(x0,0,1),corner(x1,0,-1),
                                                   corner(x1,1,-1),corner(x0,1,1)};
                    if (std::abs(corners[1].x-corners[0].x)>2*mm && std::abs(corners[2].x-corners[3].x)>2*mm)
                        lug(corners,outer);
                }
            }
        }
    }
    V2 section(float z,float side) const {
        V2 best{-10*side,origin.y};
        for (const auto& [a,b]:outline) {
            const float z0=glm::dot(a-origin,forward),z1=glm::dot(b-origin,forward);
            if (z<std::min(z0,z1) || z>std::max(z0,z1) || std::abs(z1-z0)<1.e-8f) continue;
            const auto pos=glm::mix(a,b,(z-z0)/(z1-z0));
            const float x=glm::dot(pos-origin,across);
            if (side*x>side*best.x) best={x,pos.y};
        }
        return best;
    }
    Anchor attach(V2 point) const {
        const auto pos=origin+across*point.x+forward*point.y;
        Triangle hit=contact.front();
        V3 w{1,0,0};
        float best=-1.e9f;
        const auto cross=[](V3 a,V3 b){return a.x*b.z-a.z*b.x;};
        for (const auto& t:contact) {
            const auto a=shell.positions[t[0]];
            const auto u=shell.positions[t[1]]-a,v=shell.positions[t[2]]-a;
            const float det=cross(u,v);
            if (std::abs(det)<1.e-12f) continue;
            const float y=cross(pos-a,v)/det,z=cross(u,pos-a)/det;
            const float d=std::min({1-y-z,y,z});
            if (d>best) {best=d;hit=t;w={1-y-z,y,z};}
            if (best>=-.0001f) break;
        }
        w=glm::max(w,V3(0));w/=w.x+w.y+w.z;
        const auto q=shell.positions[hit[0]]*w.x+shell.positions[hit[1]]*w.y+shell.positions[hit[2]]*w.z;
        return {q,{0,-1,0},hit[w.x>w.y?(w.x>w.z?0:2):(w.y>w.z?1:2)],interpolate_skin(skin,hit,w)};
    }
    void lug(std::array<V2,4> c,bool outer) {
        const V3 down{0,-1,0};
        const float depth=mm*f.depth;
        const float bevel=std::min(mm*f.bevel,depth*.55f);
        const V2 mid=.25f*(c[0]+c[1]+c[2]+c[3]);
        const float width=std::abs(c[0].x-c[1].x);
        const float size=std::min(width,std::abs(c[3].y-c[0].y));
        // Cut off the four corners, then inset the contact patch. Side normals
        // turn at the corner breaks, never across the flat walking surface.
        std::array<V2,8> points;
        for (Id k=0;k<4;++k) {
            points[2*k]=glm::mix(c[k],c[(k+3)%4],.14f);
            points[2*k+1]=glm::mix(c[k],c[(k+1)%4],.14f);
        }
        const float inset=std::min(.42f,2*bevel/std::max(mm,size));
        std::array<Anchor,8> skirt,patch;
        for (Id k=0;k<8;++k) {
            skirt[k]=attach(points[k]);
            patch[k]=attach(glm::mix(points[k],mid,inset)).lift(depth);
            // Shoulder lugs curl up the sidewall. Keep the root inside the
            // rubber even as the outside tread edge projects past the last.
            const auto flare=outer && (k==2 || k==3 || k==4 || k==5)?
                std::min(8.f*mm,depth*.86f+f.gap*.5f*mm):0.f;
            const auto offset=across*(mid.x>0?flare:-flare);
            skirt[k].p+=offset;
            patch[k].p+=.69f*offset;

        }
        for (Id k=0;k<8;++k) {
            const auto a=points[k],b=points[(k+1)%8];
            const auto u=unit(across*(b.x-a.x)+forward*(b.y-a.y),across);
            const auto outward=glm::cross(u,down)*(mid.x>0?1.f:-1.f);
            const auto n=glm::normalize(outward+down);
            const auto base=build.mark();
            for (const auto i:{k,(k+1)%8}) {
                const float t=i==k?0.f:1.f;
                auto basePoint=skirt[i].lift(-1.4f*mm);
                if (outer && (i==2 || i==3 || i==4 || i==5)) {
                    basePoint.p.y+=std::min(depth*.93f,8*mm);
                    basePoint.p-=across*(mid.x>0?1.f:-1.f)*std::min(7.f*mm,depth*.9f);
                }
                build.vertex(basePoint,outward,u,SurfaceKind::rubber,t,0);
                if (bevel>0.f) {
                    build.vertex(skirt[i].lift(depth-bevel),outward,u,SurfaceKind::rubber,t,.41f);
                    build.vertex(skirt[i].lift(depth-bevel),n,u,SurfaceKind::rubber,t,.44f);
                }
                build.vertex(patch[i],bevel>0.f?n:outward,u,SurfaceKind::rubber,t,.7f);
            }
            build.bridge(base,base+(bevel>0.f?4:2),1);
            if (bevel>0.f) build.bridge(base+2,base+6,1);
        }
        const auto cap=build.mark();
        for (Id k=0;k<8;++k) {
            const auto p=glm::mix(points[k],mid,inset);
            const auto uv=(p-mid)/std::max(size,mm);
            build.vertex(patch[k],down,across,SurfaceKind::rubber,
                         .5f+glm::clamp(.35f*uv.x,-.47f,.47f),.86f+glm::clamp(.17f*uv.y,-.12f,.12f));
        }
        for (Id k=1;k<7;++k) build.tri(cap,cap+k,cap+k+1);
    }
};
} // namespace

GarmentDetails garment_details(const Pattern& p,const Sheet& s,const ClothShell& shell,const Skin& skin) {
    if (!has_details(p)) return {};
    if (skin.size()!=s.points.size() || shell.positions.size()<s.points.size())
        throw std::runtime_error("Cannot attach trim to a different fitting mesh.");
    Builder b;
    b.compact=p.footwear.compact;
    const float mm=p.height/1780.f;
    fringe(b,p,s,shell,skin,mm);
    if (!has_footwear(p)) return std::move(b.result);
    for (int leg:{-1,1}) {
        std::array<Id,2> upper{UINT32_MAX,UINT32_MAX};
        for (Id i=0;i<p.panels.size();++i) {
            const auto& t=p.panels[i];
            if (t.leg==leg && t.forepart && !t.sole) upper[t.forepart>0]=i;
        }
        if (p.footwear.lacing && upper[0]!=UINT32_MAX && upper[1]!=UINT32_MAX) {
            const Quarter left(p.panels[upper[0]],upper[0],s,shell,skin);
            const Quarter right(p.panels[upper[1]],upper[1],s,shell,skin);
            if (!left.faces.empty() && !right.faces.empty()) Lacing{b,left,right,p.footwear,mm}.make();
        }
        if (p.footwear.tread) Tread{b,p.footwear,s,shell,skin,mm,{}}.make(p,leg);
    }
    trim(b,p,s,shell,skin,mm);
    return std::move(b.result);
}
} // namespace nane::tailoring
