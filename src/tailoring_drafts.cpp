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

// Millimetres on a 1.78 m block. Store these separately from the actual
// contours so that grading can preserve user cuts, trim and painted fabric.
std::span<const Measure> measures(Id style) {
    static constexpr Measure shoe[]{
        {"sole","Sole height",9,45,17},{"shaft","Collar height",0,240,5},
        {"width","Side ease",3,28,11},{"toe","Toe room",5,45,15},
        {"vamp","Instep ease",3,32,9},{"heel","Heel lift",0,28,4}};
    static constexpr Measure boot[]{
        {"sole","Sole height",9,45,18},{"shaft","Collar height",0,240,76},
        {"width","Side ease",3,28,12},{"toe","Toe room",5,45,17},
        {"vamp","Instep ease",3,32,12},{"heel","Heel lift",0,28,11}};
    static constexpr Measure hat[]{
        {"depth","Forehead drop",60,135,68},{"ease","Hair room",4,46,7},
        {"rise","Crown rise",8,105,26},{"band","Turn-up",15,75,48}};
    static constexpr Measure trapper[]{
        {"depth","Forehead drop",60,135,73},{"ease","Hair room",4,46,12},
        {"rise","Crown rise",8,105,25},{"band","Turn-up",15,75,54},
        {"flap","Ear flap",38,158,119}};
    static constexpr Measure glove[]{
        {"gap","Finger ease",.15f,4,.65f},{"cuff","Cuff length",25,155,67},
        {"ease","Wrist ease",3,28,9},{"opening","Open fingertips",0,100,0}};
    static constexpr Measure scarf[]{
        {"height","Wrap height",45,144,94},{"ease","Neck ease",4,58,21},
        {"drop","Long end",135,650,314},{"width","End width",45,148,113},
        {"offset","Shorten end",0,115,82}};
    switch (style) {
    case 9:return shoe;
    case 10:return boot;
    case 11:return hat;
    case 12:return trapper;
    case 13:return glove;
    case 14:return scarf;
    default:return {};
    }
}

namespace {
// Left and right edges on the clockwise outline made by strip().
Id edge_at(Id rows,Id j,bool right) {return right?1+j:2*rows-1-j;}
void sides(Pattern& p,Id a,Id b,Id rows) {
    for (Id j=0;j+1<rows;++j) for (bool right:{false,true}) {
        const auto e=edge_at(rows,j,right);
        join(p,a,e,b,e);
    }
}

void footwear(Pattern& p,const Body& b,const Dimensions& d,float h) {
    p.slot=3;
    constexpr Id upper=9,sole=4;
    for (Id foot=0;foot<2;++foot) {
        const auto ankle=b.joint((b.soma?24:25)+foot*4);
        const auto toe=b.joint((b.soma?25:26)+foot*4);
        const int sign=ankle.x>0?1:-1;
        auto forward=V3(toe.x-ankle.x,0,toe.z-ankle.z);
        if (glm::length(forward)<.01f*h) throw std::runtime_error("Missing foot direction.");
        forward=glm::normalize(forward);
        const auto across=V3(forward.z,0,-forward.x);
        const auto origin=V3(ankle.x,0,ankle.z);
        const float collar=std::max(ankle.y+.023f*h+d[4]*.55f,d[0]+d[5]+.038f*h)+d[1];
        Slice foot_box,shin;
        float ground=0;
        for (const auto& v:b.vertices) {
            if (sign*v.p.x<0 || v.p.y>collar+.017f*h) continue;
            const auto a=v.p-origin;
            const V3 q{glm::dot(a,across),v.p.y,glm::dot(a,forward)};
            if (std::abs(q.x)>.13f*h) continue;
            ground=std::min(ground,v.p.y);
            if (v.p.y<ankle.y+.023f*h) foot_box.add(q);
            if (std::abs(v.p.y-collar)<.017f*h) shin.add(q);
        }
        if (!foot_box.valid() || !shin.valid()) throw std::runtime_error("No foot or shin in the fitting surface.");
        const auto& f=foot_box;
        const float front=f.z1+d[3]+.004f*h,rear=f.z0-d[2],center=.5f*(front+rear);
        const float radius=.5f*(f.x1-f.x0)+d[2];
        const float cx=.5f*(f.x0+f.x1);
        const float top_x=.5f*(shin.x0+shin.x1),top_r=std::max(.5f*(shin.x1-shin.x0)+d[2],.68f*radius);
        const float top_z=shin.z(),top_depth=std::max(.5f*(shin.z1-shin.z0)+d[2],.77f*radius);
        const auto first=Id(p.panels.size());
        // Four quarters trace a single last. The outsole folds under to
        // a common longitudinal seam, leaving just the ankle opening.
        for (Id side=0;side<2;++side) for (Id tip=0;tip<2;++tip) {
            const float xsign=side?1.f:-1.f;
            const auto prefix=std::string(foot?"Right ":"Left ")+(sign*xsign>0?"outer ":"inner ")+(tip?"toe ":"heel ");
            // The counter follows the Achilles, independently of the length
            // gained across the instep. The forefoot widens at the ball then
            // rolls down around the toes, rather than ending in a point.
            const auto make=[&](float level,float t,float width,float rearMix,float inset,auto y) {
                const float z=glm::mix(top_z,center,t);
                const float end=tip?glm::mix(top_z+top_depth,front,t)-inset:
                    glm::mix(top_z-top_depth,rear,rearMix)+inset*.12f;
                const float depth=std::abs(end-z);
                const float r=glm::mix(top_r,radius,t)*width;
                const float len=depth+.55f*r;
                return row(-level,len,[&](float u) {
                    const float a=tip?u:u-1.f;
                    const float s=std::sin(.5f*pi*a);
                    const float l=z+depth*s;
                    const float flare=tip?.87f:.44f;
                    const float profile=std::cos(.5f*pi*a)*(1.f+flare*t*s*s);
                    const float waist=tip?.89f+.11f*glm::smoothstep(.02f,.41f,s):
                        .89f-.18f*glm::smoothstep(.12f,.87f,-s);
                    const float mid=glm::mix(top_x,cx,t)-sign*.097f*r*t*glm::smoothstep(.55f,1.f,s);
                    const float x=mid+xsign*r*profile*glm::mix(1.f,waist,t);
                    return origin+x*across+l*forward+V3(0,y(l,s),0);
                },tip?.5f*len:-.5f*len);
            };
            const auto rocker=[&](float z) {
                return .009f*h*glm::smoothstep(front-.069f*h,front,z);
            };
            const auto base=[&](float z,float){
                return d[0]+d[5]*(1-glm::smoothstep(.012f*h,center+.023f*h,z))+rocker(z);
            };
            const float instep=ankle.y+.012f*h+.7f*d[4];
            const float fall=std::max(.006f*h,collar-instep);
            const float toeBox=std::max(.038f*h+.73f*d[4],base(front,1)+.015f*h);
            const auto vamp=[&](float z,float s) {
                return std::max(base(z,s)+.011f*h,glm::mix(instep-.013f*h,toeBox,
                    glm::smoothstep(front*.29f,front*.85f,z)));
            };
            std::vector<Guide> rows{
                make(0,0,1.06f,0,0,[&](float,float s){return collar-fall*.14f*std::max(0.f,-s);}),
                make(fall*.39f,.012f,1,.035f,0,[&](float,float s){return collar-fall*(.39f-.07f*s);}),
                make(fall*.83f,.079f,1.035f,.25f,0,[&](float,float s){return instep+fall*(.17f+.03f*s);}),
                make(fall+.012f*h,.19f,1.08f,.55f,0,[&](float z,float s){return std::max(base(z,s)+.025f*h,instep-.003f*h);}),
                make(fall+.046f*h,.46f,1.075f,.84f,0,[&](float z,float s){
                    const float support=glm::mix(base(z,s),instep,.73f);
                    const float slope=glm::smoothstep(0.f,.82f,s);
                    return glm::mix(support,std::max(vamp(z,s)+.003f*h,instep-.023f*h),slope);}),
                make(fall+.079f*h,.76f,1.015f,1,0,[&](float z,float s){return glm::mix(vamp(z,s),base(z,s)+.022f*h,.52f-.46f*s);}),
                make(fall+.107f*h,.95f,1.015f,1,.005f*h,[&](float z,float s){return glm::mix(base(z,s)+.014f*h,toeBox,.94f*glm::smoothstep(0.f,1.f,s));}),
                make(fall+.12f*h,1,1.012f,1,.0019f*h,[&](float z,float s){return base(z,s)+.007f*h+std::max(0.f,s)*(toeBox-base(z,s)-.007f*h)*.31f;}),
                make(fall+.133f*h,1,1,1,0,base)
            };
            auto& up=strip(p,prefix+"upper",std::move(rows),side!=0,3,{.353f,.187f,.097f});
            up.leg=sign;up.finish=9;up.curved=true;
            up.forepart=tip?int(xsign):0;
            up.thread={.665f,.461f,.282f};
            up.fabric.weave=0;up.fabric.roughness=.67f;up.fabric.thickness=.0025f*h;
            const float depth=d[0]+d[5];
            const auto floor=[&](float z,float){
                const float arch=glm::smoothstep(.0f,.048f*h,z)*(1-glm::smoothstep(.048f*h,.099f*h,z));
                return ground-.0004f*h+rocker(z)*glm::smoothstep(f.z1,front,z)+.16f*d[5]*arch;
            };
            auto& bottom=strip(p,prefix+"sole",{
                make(0,1,1,1,0,base),
                make(depth*.40f,1,1.056f,1,-.002f*h,[&](float z,float s){return glm::mix(base(z,s),floor(z,s),.36f);}),
                make(depth,1,1.035f,1,0,floor),
                make(depth+radius,1,0,1,.70f*radius,floor)
            },side!=0,3,{.115f,.107f,.095f});
            bottom.forepart=tip?int(xsign):0;bottom.sole=true;bottom.leg=sign;bottom.finish=10;
            bottom.fabric.thickness=.0015f*h;bottom.fabric.weave=0;bottom.fabric.bend=1;
            const Id k=first+side*4+tip*2;
            join(p,k,upper,k+1,0,true);
        }
        for (Id part=0;part<2;++part) {
            const auto n=part?sole:upper;
            const Id k=first+part;
            for (Id j=0;j+1<n;++j) {
                const auto a=edge_at(n,j,false),c=edge_at(n,j,true);
                join(p,k,a,k+4,a);
                join(p,k+2,c,k+6,c);
                for (Id i:{k,k+4}) join(p,i,c,i+2,a,true);
            }
        }
        for (Id i:{first+1,first+3}) join(p,i,sole,i+4,sole);
    }
}

void headwear(Pattern& p,const Body& b,const Dimensions& d,float h) {
    p.slot=4;
    p.spacing=std::max(.009f,.0075f*h);
    const float rim=b.height-d[0],rise=d[2],fold=d[3],flap=d[4];
    // Separate the brow from the ears. A single bounding box including the
    // cheekbones and nose leaves a large air gap above the temples.
    Slice crown,ears;
    for (const auto& v:b.vertices) {
        if (std::abs(v.p.x)>.12f*h) continue;
        if (v.p.y>=rim-.012f*h) crown.add(v.p);
        if (v.p.y>=rim-.065f*h && v.p.y<=rim+.016f*h) ears.add(v.p);
    }
    if (!crown.valid() || !ears.valid()) throw std::runtime_error("Missing crown in the fitting surface.");
    const float x=(crown.x0+crown.x1)*.5f,z=crown.z();
    const float rx=(crown.x1-crown.x0)*.5f+d[1],rz=(crown.z1-crown.z0)*.5f+d[1];
    const float ear=std::max(0.f,(ears.x1-ears.x0)*.5f+d[1]-rx);
    const float length=Oval{rx,rz,z}.quarter();
    const float dome=d[0]+rise;
    const V3 wool=flap?V3(.235f,.148f,.096f):V3(.223f,.254f,.266f);
    const V3 trim=flap?V3(.735f,.605f,.444f):wool*1.06f;
    // Four gores allow the turned forehead and the long side flaps to
    // follow separate curves. Join each return along the actual folded edge.
    for (Id k=0;k<2;++k) for (Id side=0;side<2;++side) {
        const auto prefix=std::string(k?"Back ":"Front ")+(side?"right ":"left ");
        const auto arc=[&](float drop,float y,float scale,float band=0.f,float roll=0.f,float up=0.f) {
            return row(-drop,length*scale,[&](float t) {
                const float u=side?t:1-t;
                const float a=.5f*pi*u;
                const float lateral=std::sin(a),azimuth=std::cos(a);
                const float s=side?lateral:-lateral;
                const float under=glm::smoothstep(.38f,.94f,u);
                const float occipital=k?azimuth:0;
                const float dropOff=flap?
                    glm::mix(k?.054f*h:0.f,flap,glm::smoothstep(k?.18f:.45f,.844f,u)):
                    h*(k?.056f+.004f*occipital*occipital:.056f*s*s);
                const float turn=flap?glm::mix(k?.35f:1.5f,.24f,glm::smoothstep(.27f,.68f,u)):1.f;
                const float wrinkle=.002f*h*std::sin(2*pi*u)*std::sin(3.3f*band+.71f*s);
                const float temple=flap?0.f:.005f*h*band*std::sin(pi*u);
                const float radial=(flap?roll:roll*(.72f+.28f*azimuth))+wrinkle+temple;
                const float taper=flap?.006f*h*under*band*band:0;
                const float earRise=ear*band*under*(1-(flap?0.f:.45f)*up/fold);
                const float dx=rx*scale+earRise+radial-taper;
                const float dz=rz*scale+radial+(k?.0045f*h*(1-band)*scale:0.f);
                const float height=y-band*dropOff+up*turn-.003f*h*s*band;
                return V3(x+dx*s,height,z+(k?-dz:dz)*azimuth-.0045f*h*(1-band));
            });
        };
        auto& cap=strip(p,prefix+"crown",{
            row(0,rx*.245f,[&](float t) {
                const float s=side?t:t-1;
                return V3(x+rx*.245f*s,rim+dome-.027f*dome*s*s,z-.0045f*h);
            }),
            arc(.28f*rz,rim+.932f*dome,.435f),
            arc(.48f*rz,rim+.81f*dome,.684f),
            arc(.66f*rz,rim+.638f*dome,.859f),
            arc(.74f*rz+.16f*dome,rim+.46f*dome,.968f,.045f),
            arc(.74f*rz+.32f*dome,rim+.26f*dome,1,.32f),
            arc(.74f*rz+.64f*dome+.5f*flap,rim,1,1)
        },k!=0,5,wool);
        cap.curved=true;cap.finish=flap?13:11;cap.fabric.weave=flap?0:2;
        cap.fabric.thickness=.0038f*h;
        auto& band=strip(p,prefix+"turn-up",{
            arc(0,rim,1,1,.008f*h,fold),
            arc(fold*.18f,rim,1,1,.011f*h,fold*.91f),
            arc(fold*.58f,rim,1,1,.012f*h,fold*.39f),
            arc(fold+.005f*h,rim-.0035f*h,1,1,.010f*h),
            arc(fold+.013f*h,rim-.0075f*h,1,1,.0055f*h),
            arc(fold+.022f*h,rim,1,1)
        },k==0,5,trim);
        band.curved=true;band.finish=flap?12:11;band.fabric.weave=flap?0:2;
        band.fabric.thickness=.003f*h;
        const auto base=Id(p.panels.size()-2);
        join(p,base,7,base+1,6);
    }
    for (Id i:{0u,1u}) {
        const Id n=i?6:7;
        for (Id j=0;j+1<n;++j) {
            const auto l=edge_at(n,j,false),r=edge_at(n,j,true);
            join(p,i,l,i+4,l);
            join(p,i+2,r,i+6,r);
            for (Id k:{i,i+4}) join(p,k,r,k+2,l,true);
        }
    }
    for (Id i:{0u,2u}) join(p,i,0,i+4,0);
    // The leather chin tabs sit outside the turned pile. Use the centre
    // of each fitted ear seam so the tabs follow the drop and band width.
    if (flap) for (Id side=0;side<2;++side) {
        const float sign=side?1.f:-1.f;
        const auto edge=p.panels[2*side+1].guides.front().arc[side?4:0];
        const float roll=.24f*fold;
        const auto strap=[&](float drop,float offset,float sweep,float width) {
            return row(-drop,width*h,[&](float t) {
                const float turn=sign*(.5f-t);
                return edge+V3(sign*h*(offset-.0018f*turn*turn),.023f*h-drop,h*(sweep+turn*width));
            });
        };
        const float at=.023f*h+roll;
        const float loose=std::min(.042f*h,.33f*flap);
        auto& tab=strip(p,side?"Right chin tab":"Left chin tab",{
            strap(0,.001f,.0f,.014f),strap(.005f*h,.001f,.0f,.020f),
            strap(.016f*h,.003f,.0f,.020f),strap(.024f*h,.006f,.0f,.018f),
            strap(at+.004f*h,.006f,.002f,.017f),strap(at+loose,.003f,.012f,.017f),
            strap(at+loose+.006f*h,.002f,.014f,.011f)
        },false,3,{.156f,.092f,.061f});
        tab.fabric.weave=0;tab.fabric.roughness=.58f;tab.fabric.thickness=.0025f*h;
        tab.finish=14;tab.thread={.623f,.465f,.306f};tab.curved=true;
    }
}

void gloves(Pattern& p,const Body& b,const Dimensions& d,float h) {
    p.slot=5;
    for (Id k=0;k<2;++k) {
        const auto bone=b.soma?(k?19:13):(k?18:10);
        const auto wrist=b.joint(bone),elbow=b.joint(bone-1);
        const auto along=glm::normalize(elbow-wrist);
        const auto u=glm::normalize(glm::cross(along,V3(0,0,1)));
        const auto v=glm::cross(u,along);
        const std::string name=k?"Right ":"Left ";
        auto& palm=p.panels.emplace_back();
        palm.name=name+"hand";
        palm.hand=k?-1:1;
        const float overlap=std::min(.047f*h,d[1]*.81f);
        palm.rings={{{-.156f*h,overlap},{.156f*h,overlap},{.156f*h,-.254f*h+d[3]},{-.156f*h,-.254f*h+d[3]}}};
        set_fabric(palm.fabric,2);
        palm.fabric.color={.246f,.174f,.128f};
        palm.fabric.weave=0;palm.finish=9;palm.thread={.57f,.41f,.26f};
        palm.fabric.thickness=.00075f*h;
        const Id first=Id(p.panels.size());
        for (Id half=0;half<2;++half) {
            std::vector<Guide> guide;
            for (float t:{1.f,.88f,.37f,0.f}) {
                const float y=glm::mix(-.009f*h,d[1],t);
                const auto center=wrist+along*y;
                // Centre the band on the actual wrist section. A radius
                // measured from an off-centre joint flares the opposite side.
                V2 low(-.019f*h),high(.019f*h);
                for (const auto& a:b.vertices) {
                    const auto q=a.p-center;
                    if (std::abs(glm::dot(q,along))>=.009f*h || glm::length(q)>=.084f*h) continue;
                    const V2 xy{glm::dot(q,u),glm::dot(q,v)};
                    low=glm::min(low,xy);high=glm::max(high,xy);
                }
                const auto mid=.5f*(low+high);
                const auto r=.5f*(high-low)+V2(d[2]+.002f*h);
                guide.push_back(ellipse(y-d[1],pi*.5f*(r.x+r.y),center+mid.x*u+mid.y*v,
                    u*r.x,v*(half?-r.y:r.y),-pi*.5f,pi));
            }
            auto& cuff=strip(p,name+(half?"inner cuff":"outer cuff"),std::move(guide),half!=0,5,{.206f,.19f,.161f});
            cuff.finish=11;cuff.fabric.weave=2;
        }
        sides(p,first,first+1,4);
    }
}

void scarf(Pattern& p,const Body& b,const Dimensions& d,float h) {
    p.slot=6;p.formed=false;
    const auto neck=b.joint(5);
    const float top=std::min(neck.y+.032f*h,b.height-.212f*h);
    const float width=d[3],r=.072f*h+d[1];
    const float z=neck.z+.008f*h;
    constexpr V3 plaid{.458f,.171f,.118f};
    const auto wool=[&](Panel& panel) {
        panel.fabric.weave=7;panel.fabric.repeat=.088f*h;
        panel.fabric.bend=.66f;panel.fabric.thickness=.005f*h;
        panel.pressed=true;panel.curved=true;
    };
    // Two diagonal rolls run around the neck. Their edges sit higher on
    // the shoulders and the front sags below the jaw. The bottom turn
    // folds in above the selvages where the hanging lengths are sewn.
    constexpr std::array<V2,9> profile{{{0,0},{.08f,.013f},{.24f,.021f},{.4f,.017f},
        {.51f,.007f},{.62f,.023f},{.77f,.032f},{.92f,.031f},{1,.021f}}};
    const float fall=d[0]+.056f*h;
    const float run=pi*(r+.016f*h);
    for (Id k=0;k<2;++k) {
        std::vector<Guide> sections;
        for (auto section:profile) {
            const float t=section.x,puff=section.y;
            sections.push_back(row(-fall*t,run,[&](float v) {
                const float a=pi*(v-.5f),s=std::sin(a),c=std::cos(a);
                const float front=k?0.f:c;
                const float bias=(.008f-.021f*t)*s;
                const float dip=front*(.038f+.009f*std::sin(3*a));
                const float height=top+(bias-dip)*h-t*d[0]*(.49f+.51f*front);
                const float thick=(1+.22f*std::sin(3*a+4*t))*puff*h;
                const float depth=r+thick+front*(.012f+.023f*t)*h;
                return V3((r+thick)*s,height,z+(k?-depth:depth)*c);
            }));
        }
        auto& wrap=strip(p,k?"Back wrap":"Front wrap",std::move(sections),k!=0,5,plaid);
        wool(wrap);
        for (float u:{-.45f,-.26f,0.f,.26f,.45f}) {
            const V2 q{u*run,0};
            p.pins.push_back({k,q,wrap.place(q)});
        }
    }
    const Id rows=Id(profile.size());
    sides(p,0,1,rows);
    const float tab=std::min(.65f*width,.34f*run);
    for (float x:{-tab,0.f,tab}) insert_corner(p,{0,0,rows},{x,-fall});
    for (Id i=0;i<2;++i) {
        const float length=std::max(.060f*h,d[2]-(i?d[4]:0));
        const auto hem=[&](float u){return p.panels[0].place({(u+float(i)-1.f)*tab,-fall});};
        std::vector<Guide> sections;
        for (float t:{0.f,.13f,.36f,.63f,.86f,1.f}) {
            const float shape=glm::smoothstep(0.f,.41f,t);
            sections.push_back(row(-length*t,glm::mix(tab,width,shape),[&](float u) {
                const auto root=hem(u);
                const float tip=u-.5f;
                const float bias=i?.267f-.27f*t:-.028f-.052f*t;
                const float pleat=.010f*std::sin(2.6f*pi*u+1.9f*t+i)+.012f*std::cos(pi*tip);
                const float x=width*(bias+.93f*tip+.055f*std::sin(5*t+i));
                const float y=root.y-length*t+shape*tip*h*(i?.029f:-.024f);
                const float dz=pleat+tip*(i?.019f:-.024f)+(i?.024f:.081f);
                return V3(glm::mix(root.x,x,shape),y,
                          glm::mix(root.z,z+r+(.039f+dz)*h,shape));
            }));
        }
        auto& end=strip(p,i?"Short end":"Long end",std::move(sections),false,5,plaid);
        wool(end);end.fringe=.046f*h;
        join(p,0,rows+2-i,i+2,0,true);
    }
}
} // namespace

Pattern accessory(const Body& b,Id style,const Dimensions& dimensions) {
    Pattern p;
    p.height=b.height;p.block=style;p.formed=true;p.dimensions=dimensions;
    const float h=b.height/1.78f;
    p.spacing=std::clamp(.010f*h,.009f,.018f);
    Dimensions d{};
    Id i=0;
    for (auto m:measures(style)) {
        const auto value=dimensions[i];
        if (!(value>=m.low && value<=m.high)) throw std::runtime_error("Invalid accessory measurement.");
        d[i++]=value*.001f*h;
    }
    switch (style) {
    case 9:
        p.footwear.pairs=5;p.footwear.cuff=12;p.footwear.welt=2;p.footwear.cord=3.5f;p.footwear.spread=34;
        p.footwear.tread=2;p.footwear.depth=3;p.footwear.rows=13;
        p.footwear.lace={.74f,.68f,.55f};
        p.footwear.reach=65;
        footwear(p,b,d,h);break;
    case 10:
        p.footwear.pairs=7;p.footwear.spread=43;p.footwear.reach=63;
        p.footwear.lace={.56f,.364f,.17f};p.footwear.metal={.69f,.50f,.26f};
        p.footwear.cuff=32;p.footwear.depth=7;p.footwear.rows=12;
        footwear(p,b,d,h);break;
    case 11:case 12:headwear(p,b,d,h);break;
    case 13:gloves(p,b,d,h);break;
    case 14:scarf(p,b,d,h);break;
    default:throw std::runtime_error("Unknown accessory type.");
    }
    return p;
}
} // namespace nane::tailoring
