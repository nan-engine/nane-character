#include "tailoring.hpp"

#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace nane::tailoring {
namespace {
constexpr float pi=3.14159265359f;

struct Slice {
    float x0=10,x1=-10,z0=10,z1=-10;
    void add(V3 v) {
        x0=std::min(x0,v.x);x1=std::max(x1,v.x);
        z0=std::min(z0,v.z);z1=std::max(z1,v.z);
    }
    [[nodiscard]] bool valid() const {return x1>x0 && z1>z0;}
    [[nodiscard]] float z() const {return .5f*(z0+z1);}
};
struct Oval {
    float width,depth,z;
    [[nodiscard]] float quarter() const {
        return pi*.25f*(3*(width+depth)-std::sqrt((3*width+depth)*(width+3*depth)));
    }
};

Slice section(const Body& b,float y,int side,bool torso) {
    Slice s;
    for (auto t:b.faces) {
        for (Id i=0;i<3;++i) {
            const auto& a=b.vertices[t[i]];
            const auto& c=b.vertices[t[(i+1)%3]];
            if ((a.p.y>y)==(c.p.y>y)) continue;
            const auto joint=a.skin.joints[0];
            if (torso && (b.soma ? (joint>=11 && joint!=16) :
                ((joint>=8 && joint<=14) || (joint>=16 && joint<=34)))) continue;
            auto v=glm::mix(a.p,c.p,(y-a.p.y)/(c.p.y-a.p.y));
            if (std::abs(v.x)>.15f*b.height || (side && side*v.x<-.001f)) continue;
            v.x=std::abs(v.x);
            s.add(v);
        }
    }
    return s;
}

Oval torso_at(const Body& b,float y,float ease) {
    const auto s=section(b,y,0,y>b.hips+.04f*b.height);
    if (!s.valid()) return {.084f*b.height+ease,.063f*b.height+ease,0};
    return {s.x1+ease,(s.z1-s.z0)*.5f+ease,s.z()};
}

template<class F>
Guide row(float y,float w,F point,float x=0) {
    Guide g{y,x-w*.5f,x+w*.5f};
    for (Id i=0;i<5;++i) g.arc[i]=point(float(i)*.25f);
    return g;
}

Guide ellipse(float y,float w,V3 center,V3 u,V3 v,float start,float sweep,float x=0) {
    return row(y,w,[&](float t) {
        const auto a=start+sweep*t;
        return center+std::sin(a)*u+std::cos(a)*v;
    },x);
}

Panel& strip(Pattern& p,std::string label,std::vector<Guide> guide,bool back,Id material,V3 color) {
    auto& piece=p.panels.emplace_back();
    piece.name=std::move(label);
    piece.guides=std::move(guide);
    piece.back=back;
    auto& rim=piece.rings.emplace_back();
    const auto& rows=piece.guides;
    rim.emplace_back(rows.front().left,rows.front().y);
    for (const auto& r:rows) rim.emplace_back(r.right,r.y);
    for (std::size_t k=rows.size();k-->1;) rim.emplace_back(rows[k].left,rows[k].y);
    set_fabric(piece.fabric,material);
    piece.fabric.color=color;
    return piece;
}

void join(Pattern& p,Id a,Id i,Id b,Id j,bool reverse=false) {
    sew(p,{a,0,i},{b,0,j},reverse);
}

void jeans_finish(Panel& piece,float scale) {
    piece.topstitch=true;
    piece.binding=.015f*scale;
    piece.thread={.87f,.568f,.272f};
    piece.fabric.stretch=.173f;
    piece.fabric.bend=.45f;
    piece.fabric.repeat=.095f;
}
} // namespace

Pattern jeans(const Body& b) {
    Pattern p;
    const float h=b.height/1.78f;
    p.slot=1;p.height=b.height;p.spacing=.0195f*h;
    const float top=b.hips+.139f*h,hip=b.hips,band=top-.043f*h;
    const auto waist=torso_at(b,top,.009f*h),seat=torso_at(b,band,.011f*h);
    // One waistband half per side of the body. Split its lower edge at
    // centre front/back for the two separately cut trouser halves.
    for (Id back=0;back<2;++back) {
        const auto ribbon=[&](float y,Oval o) {
            return ellipse(y-top,2*o.quarter(),{0,y,o.z},{o.width,0,0},{0,0,back?-o.depth:o.depth},-pi*.5f,pi);
        };
        auto& panel=strip(p,back?"Back waistband":"Front waistband",{ribbon(top,waist),ribbon(band,seat)},
                          back!=0,3,{.118f,.193f,.281f});
        jeans_finish(panel,h);
        panel.finish=3+back;
        panel.binding=.006f*h;
        insert_corner(p,{back,0,2},{0,band-top});
        const auto samples=std::max(2,int(std::round(2*waist.quarter()/p.spacing)));
        for (int k=0;k<=samples;++k) {
            if (back && (k==0 || k==samples)) continue;
            if (k%3!=0 && k!=samples) continue;
            const V2 local{waist.quarter()*(2.f*float(k)/float(samples)-1),0};
            p.pins.push_back({back,local,panel.place(local)});
        }
    }
    join(p,0,1,1,1);join(p,0,4,1,4);
    constexpr Id stations=9,rise=3;
    const auto inner=[](Id i){return 2*stations-1-i;};
    for (Id leg=0;leg<2;++leg) {
        const int side=leg==0?1:-1;
        const auto knee=b.joint((b.soma?23:24)+(b.left_sign*side>0?0:4));
        const auto ankle=b.joint((b.soma?24:25)+(b.left_sign*side>0?0:4));
        const auto mid=std::clamp(knee.y,.41f*hip,.565f*hip);
        const float crotch=hip-.179f*h;
        const float hem=std::clamp(ankle.y+.012f*h,.083f*h,.122f*h);
        const std::array<float,stations> levels{band,hip,hip-.088f*h,crotch,
            glm::mix(crotch,mid,.44f),mid,glm::mix(mid,hem,.36f),glm::mix(mid,hem,.73f),hem};
        std::array<Slice,stations> measurements;
        for (Id i=0;i<stations;++i) measurements[i]=section(b,levels[i],side,false);
        for (Id back=0;back<2;++back) {
            const float zsign=back?-1.f:1.f;
            std::vector<Guide> rows;
            for (Id i=0;i<stations;++i) {
                const auto y=levels[i];
                const auto& s=measurements[i];
                const float drop=y-band;
                if (i<rise) {
                    const auto o=i==0?seat:Oval{s.x1+.014f*h,.5f*(s.z1-s.z0)+.018f*h,s.z()};
                    const float width=o.quarter()+(i==2?.012f*h:0);
                    rows.push_back(ellipse(drop,width,{0,y,o.z},{side*o.width,0,0},{0,0,zsign*o.depth},0,pi*.5f,
                        .14f*h-width*.5f));
                    if (i==2) {
                        // Pull the short part of the crotch curve inwards.
                        rows.back().arc[0].z=o.z+zsign*o.depth*(back?.58f:.71f);
                    }
                    continue;
                }
                if (!s.valid()) throw std::runtime_error("No leg section for the jeans pattern.");
                const float ease=(i>=7?.025f:.015f)*h;
                const float outside=s.x1+ease;
                const float inner_x=i==rise?0.f:std::max(.0035f*h,s.x0-ease);
                const float cx=(outside+inner_x)*.5f;
                const float rx=std::min(cx-.001f*h,std::max((outside-inner_x)*.5f,.071f*h));
                const float rz=std::max(.071f*h,(s.z1-s.z0)*.5f+ease);
                const float width=2*Oval{rx,rz,0}.quarter();
                rows.push_back(ellipse(drop,width,{side*cx,y,s.z()},{side*rx,0,0},{0,0,zsign*rz},
                                       -pi*.5f,pi,.14f*h-width*.5f-(i>4?.018f*h:0)));
            }
            // The back rise follows a longer path than the front over the seat.
            // Let out the crotch extension without moving the leg's side seam.
            if (back) {
                constexpr std::array allowance{0.f,.016f,.03f,.05f,.046f,.038f,.031f,.023f,.02f};
                for (Id i=1;i<stations;++i) rows[i].y-=allowance[i]*h;
                rows[1].left-=.015f*h;
                rows[2].left-=.043f*h;
                rows[3].left-=.053f*h;
                rows[4].left-=.018f*h;
            } else {
                rows[1].y+=.014f*h;
                rows[2].y+=.029f*h;
                rows[3].y+=.025f*h;
                rows[4].y+=.011f*h;
            }
            auto& panel=strip(p,std::string(b.left_sign*side>0?"Left":"Right")+(back?" back leg":" front leg"),
                              std::move(rows),bool(leg)!=bool(back),3,{.166f,.276f,.411f});
            panel.leg=side;
            panel.finish=1+back;
            jeans_finish(panel,h);
            join(p,back,leg?3:2,2+leg*2+back,0,leg==0);
        }
        const Id front=2+2*leg;
        for (Id j=0;j+1<stations;++j) {
            join(p,front,j+1,front+1,j+1);
            if (j>=rise) join(p,front,inner(j),front+1,inner(j));
        }
    }
    for (Id j=0;j<rise;++j) for (Id back=0;back<2;++back) join(p,2+back,inner(j),4+back,inner(j));
    return p;
}


Pattern jacket(const Body& b) {
    Pattern p;
    const float h=b.height/1.78f;
    p.slot=2;p.height=b.height;p.spacing=.019f*h;
    constexpr Id body_rows=7,sleeve_rows=7,hood_rows=6;
    const auto inner=[](Id j){return 2*body_rows-1-j;};
    const auto finish=[&](Panel& piece) {
        piece.fabric.bend=.46f;
        piece.fabric.stretch=.21f;
        piece.fabric.recovery=.58f;
        piece.fabric.thickness=.0033f*h;
        piece.fabric.weave=3;
        piece.topstitch=true;
        piece.binding=.023f*h;
        piece.thread={.92f,.684f,.389f};
    };
    constexpr V3 shell{.731f,.284f,.121f},contrast{.122f,.184f,.225f};
    for (Id i=0;i<2;++i) {
        const float side=i?-1.f:1.f;
        const bool left=b.left_sign*side>0;
        const std::string prefix=left?"Left ":"Right ";
        const Id bone=b.soma?(left?11:17):(left?8:16);
        const auto arm=b.joint(bone),elbow=b.joint(bone+1),wrist=b.joint(bone+2);
        auto d=glm::normalize(elbow-arm);
        const auto u=glm::normalize(V3(-side*d.y,side*d.x,0));
        const float radius=.094f*h;
        const auto cap=arm+d*.031f*h;
        const auto apex=cap+u*radius;
        const auto neck=V3(side*.086f*h,b.shoulders+.102f*h,-.008f*h);
        const float under_y=b.shoulders-.152f*h;
        const auto chest=torso_at(b,under_y,.029f*h);
        const auto under=V3(side*chest.width,under_y,chest.z);
        const float hem=b.hips+.022f*h;
        const float y0=neck.y+.012f*h;
        for (Id back=0;back<2;++back) {
            const float z=back?-1.f:1.f;
            const auto center=V3(0,b.shoulders+(back?.052f:-.02f)*h,z*(back?.099f:.129f)*h);
            const auto outer=cap+V3(0,0,z*radius);
            const float top_w=.756f*glm::length(apex-neck);
            const float mid_w=glm::length(outer-center)+.027f*h;
            const auto distance=back?.111f:.139f;
            std::vector<Guide> rows{
                row(0,top_w,[&](float t){return glm::mix(neck,apex,t);},.082f*h+.5f*top_w),
                row(-distance*h,mid_w,[&](float t){
                    return glm::mix(center,outer,t)+V3(0,0,z*.025f*h*std::sin(t*pi));},.5f*mid_w)
            };
            for (float y:{under_y,glm::mix(under_y,hem,.26f),glm::mix(under_y,hem,.55f),hem+.062f*h,hem}) {
                auto o=y==under_y?chest:torso_at(b,y,(y==hem?.024f:.030f)*h);
                if (y<hem+.10f*h) {
                    const auto base=torso_at(b,hem+.026f*h,.022f*h);
                    o.width=glm::mix(o.width,base.width,.76f);
                    o.depth=glm::mix(o.depth,base.depth,.76f);
                }
                const float width=std::max(chest.quarter()*.968f,o.quarter()*(y<hem+.10f*h?.968f:1.f));
                rows.push_back(ellipse(y-y0,width,{0,y,o.z},{side*o.width,0,0},{0,0,z*o.depth},0,pi*.5f,.5f*width));
            }
            auto& torso=strip(p,prefix+(back?"back":"front"),std::move(rows),bool(i)!=bool(back),5,shell);
            finish(torso);
            torso.finish=back?6:5;
            // The shoulder seam must slide up the deltoid as the arm lifts.
            if (!back) p.pins.push_back({Id(p.panels.size()-1),{torso.guides.front().left,0},neck});
        }
        const Id panel=i*4;
        join(p,panel,0,panel+1,0);
        for (Id j=3;j<body_rows;++j) join(p,panel,j,panel+1,j);
        const float upper=glm::length(elbow-cap),lower=glm::length(wrist-elbow);
        for (Id back=0;back<2;++back) {
            const auto section_at=[&](float y,float r,V3 center) {
                return ellipse(-y,pi*r,center,u*r,{0,0,back?-r:r},-pi*.5f,pi);
            };
            auto top=section_at(0,radius,cap);
            top.arc[0]=under;
            top.arc[1]=glm::mix(under,top.arc[1],.74f);
            top.arc[4]=apex;
            const float end=upper+lower;
            std::vector<Guide> sections{
                top,
                section_at(.52f*upper,.091f*h,glm::mix(cap,elbow,.52f)),
                section_at(upper,.082f*h,elbow),
                section_at(upper+.27f*lower,.078f*h,glm::mix(elbow,wrist,.27f)),
                section_at(upper+.64f*lower,.070f*h,glm::mix(elbow,wrist,.64f)),
                section_at(end-.048f*h,.062f*h,glm::mix(elbow,wrist,.82f)),
                section_at(end+.009f*h,.055f*h,wrist+.009f*h*d)
            };
            auto& sleeve=strip(p,prefix+(back?"under sleeve":"over sleeve"),std::move(sections),
                bool(i)!=bool(back),5,contrast);
            finish(sleeve);
            sleeve.arm=i?-1:1;
            sleeve.finish=7;
            const Id piece=panel+2+back;
            insert_corner(p,{piece,0,0},{0,0});
            sleeve.rings[0][0].y-=.046f*h;
            sleeve.rings[0][2].y-=.032f*h;
            join(p,panel+back,2,piece,0,true);
            join(p,panel+back,1,piece,1,true);
        }
        for (Id j=2;j<=sleeve_rows;++j) {
            join(p,panel+2,j,panel+3,j);
            join(p,panel+2,j+sleeve_rows,panel+3,j+sleeve_rows);
        }
    }
    for (Id j=1;j+1<body_rows;++j)
        for (Id back=0;back<2;++back) join(p,back,inner(j),4+back,inner(j));
    for (Id i=0;i<2;++i) {
        const float side=i?-1.f:1.f;
        const Id body=i*4;
        const auto neck=p.panels[body].guides[0].arc[0];
        const auto front=p.panels[body].guides[1].arc[0];
        const auto rear=p.panels[body+1].guides[1].arc[0];
        const float top=b.height+.044f*h;
        const auto arc=[&](float world_y,float width,float radius,float opening,float z_front,float z_back) {
            return row(world_y-top,width*h,[&](float t) {
                const float phi=glm::mix(opening,pi,t);
                return V3(side*radius*h*std::sin(phi),world_y,
                    h*glm::mix(z_back,z_front,(1+std::cos(phi))/(1+std::cos(opening))));
            });
        };
        std::vector<Guide> sections{
            row(0,.259f*h,[&](float t){
                return V3(0,top-.06f*h*std::pow(std::abs(t-.46f)*2.f,2.f),h*glm::mix(.145f,-.102f,t));}),
            arc(b.height-.033f*h,.289f,.108f,.67f,.117f,-.143f),
            arc(b.height-.105f*h,.326f,.134f,.82f,.117f,-.158f),
            arc(b.height-.185f*h,.331f,.143f,.83f,.121f,-.157f),
            arc(b.shoulders+.113f*h,.326f,.128f,.63f,.13f,-.141f),
            row(.5f*(front.y+rear.y)-top,.324f*h,[&](float t) {
                return (t<.5f?glm::mix(front,neck,t*2.f):glm::mix(neck,rear,t*2.f-1.f))+
                       V3(side*.018f*h*std::abs(std::sin(t*2.f*pi)),0,0);
            })
        };
        auto& hood=strip(p,b.left_sign*side>0?"Left hood":"Right hood",std::move(sections),i!=0,5,shell);
        finish(hood);
        hood.binding=.017f*h;
        hood.finish=8;
        hood.fabric.bend=.57f;
        for (Id k:{1U,2U,3U}) {
            const auto& r=hood.guides[k];
            p.pins.push_back({8+i,{r.left,r.y},r.arc[0]});
        }
        if (!i) for (float x:{-.108f,-.036f,.036f,.088f}) {
            const V2 local{x*h,0};
            p.pins.push_back({8,local,hood.place(local)});
        }
        // Cut the hood neckline up over the shoulder and down toward
        // the zip. A straight lower edge folds back into the collar.
        insert_corner(p,{8+i,0,hood_rows},{0,hood.guides.back().y+.063f*h});
        auto& lower=hood.rings.front();
        lower[hood_rows].y+=.022f*h;
        lower[hood_rows+2].y-=.018f*h;
        join(p,8+i,hood_rows,body+1,inner(0));
        join(p,8+i,hood_rows+1,body,inner(0),true);
    }
    for (Id j=0;j<hood_rows;++j) join(p,8,j,9,j);
    return p;
}
} // namespace nane::tailoring
