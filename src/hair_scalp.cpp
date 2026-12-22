#include "hair_solver.hpp"

#include <algorithm>
#include <cmath>

namespace nane::hair {
namespace {
constexpr V up{0,1,0};
float sign(float x) {return x<0?-1.F:1.F;}
V arc(V a,V b,float t) {
    const float theta=std::acos(glm::clamp(glm::dot(a,b),-.9999F,.9999F));
    return unit(a*std::sin((1-t)*theta)+b*std::sin(t*theta),a);
}
float gap(const Layer& l,V p) {
    const float x=l.part*46.F;
    if (l.form==Form::part || l.form==Form::loose) return std::abs(p.x-x)*.9F+std::max(0.F,-p.z-94);
    if (l.woven && l.lanes>1) {
        float distance=100;
        for (int i=1;i<l.lanes;++i)
            distance=std::min(distance,std::abs(p.x-x-128*(float(i)/l.lanes-.5F)));
        return distance;
    }
    return 100;
}
float lane_x(const Layer& l,int lane) {
    return (float(lane)+.5F-float(l.lanes)*.5F)*((l.woven?142.F:128.F)/l.lanes);
}
int lane_of(const Layer& l,float x) {
    return std::clamp(int(((x-l.part*46.F)/128.F+.5F)*float(l.lanes)),0,l.lanes-1);
}
V tie_direction(const Layer& l,int lane) {
    const float x=lane_x(l,lane)/82.F;
    const float y=std::sin(l.tie*1.38F);
    return unit(V(x,y,-std::sqrt(std::max(.04F,1-y*y))));
}
}

V Solver::direction(float a,float t) const {
    return {std::sin(a)*std::sin(t),std::cos(t),std::cos(a)*std::sin(t)};
}
float Solver::boundary(float a) const {
    // Polar angle of the hairline at each azimuth around the head.
    constexpr std::array profile{
        glm::vec2{0,54},glm::vec2{18,53},glm::vec2{35,55},glm::vec2{44,58},
        glm::vec2{49,63},glm::vec2{60,68},glm::vec2{66,86},glm::vec2{70,104},
        glm::vec2{76,105},glm::vec2{81,92},glm::vec2{88,86},glm::vec2{101,86},
        glm::vec2{109,93},glm::vec2{115,115},glm::vec2{126,125},glm::vec2{147,134},
        glm::vec2{170,147},glm::vec2{180,149}};
    const float u=std::abs(std::remainder(a,2*pi))*180.F/pi;
    float t=profile.back().y;
    for (std::size_t i=1;i<profile.size();++i) {
        if (u>profile[i].x) continue;
        const auto p=profile[i-1],q=profile[i];
        const float f=(u-p.x)/(q.x-p.x);
        t=glm::mix(p.y,q.y,glm::mix(f,smooth(0,1,f),.35F));
        break;
    }
    const auto& l=design.layers[layer];
    t-=(1-smooth(8,26,l.fade))*smooth(130,180,u)*12.F;
    const float peak=l.form==Form::swept?.046F*smooth(12.F,0.F,u):0.F;
    return t*pi/180.F+peak-l.hairline*.011F*smooth(90,30,u)+.006F*std::sin(17*a)+.004F*std::sin(41*a);
}

bool Solver::clipped(V p) const {
    const auto& l=design.layers[layer];
    if (!contains(l,p)) return true;
    if (std::abs(p.x)>sim.radii.x*.99F && p.y<3.2F && std::abs(p.z-sim.center.z+7)<22) return true;
    for (const auto& edit:l.edits)
        if (edit.guide<0 && edit.scale==0 && glm::distance(p,edit.center)<edit.radius*.74F) return true;
    return false;
}

void Solver::scalp() {
    const auto& l=design.layers[layer];
    const bool gather=l.form==Form::ponytail || l.form==Form::braid || l.form==Form::bun;
    constexpr std::array columns{88,120,152};
    constexpr std::array rings{15,19,23};
    const int cols=columns.at(design.quality),rows=rings.at(design.quality);
    std::array<Id,columns.back()+1> last{};
    last.fill(UINT32_MAX);
    // Continuous inner layer prevents pinholes even when the camera looks
    // straight down the locks. Leave the part, temples and ears exposed.
    if (l.density>.12F || design.surface_only || l.texture_only) {
        for (int y=0;y<=rows;++y) {
            Id previous=UINT32_MAX;
            for (int i=0;i<=cols;++i) {
                // The polar chart is continuous at both the crown and the
                // meridian. Share those IDs so simplification and the SPOM
                // envelope see a closed fan, including at the last column.
                if (i && !y) {
                    last[i]=last[0];
                    continue;
                }
                const float a=2*pi*i/cols;
                const float f=1-std::pow(1-float(y)/rows,1.45F);
                const float polar=boundary(a)*f;
                const auto d=direction(a,polar);
                auto r=radial(d);
                const Id old=last[i];
                last[i]=UINT32_MAX;
                if (i==cols) {
                    last[i]=last[0];
                } else if (r.weights!=V(0) && !clipped(r.point)) {
                    // The braided part is resolved per texel. Filtering a
                    // second part into the carrier also widens the nape.
                    const float floor=l.form==Form::loose?.58F:.32F;
                    const float split=l.woven && l.lanes>1?1.F:glm::mix(floor,1.F,smooth(0,3.1F,gap(l,r.point)));
                    float coverage=glm::clamp(l.density*1.35F,0.F,1.F)*split;
                    const float dep=(boundary(a)-polar)*93.F;
                    const float front=l.form==Form::crop?.74F:.71F-.16F*smooth(.48F,.97F,std::cos(a));
                    const float width=l.fade*glm::mix(front,2.15F,smooth(-.14F,-.87F,std::cos(a)));
                    const float rim=width>0?glm::clamp(dep/width,0.F,1.F):1.F;
                    const auto uv=glm::vec2(.5F)+glm::vec2(std::sin(a),std::cos(a))*(.188F*polar);
                    last[i]=Id(sim.base.size());
                    sim.base.push_back({r,coverage*rim,layer,uv,dep});
                }
                if (i && last[i]!=UINT32_MAX && previous!=UINT32_MAX && old!=UINT32_MAX && last[i-1]!=UINT32_MAX) {
                    const auto a0=previous,b=old,c=last[i-1],d0=last[i];
                    if (y>1) sim.base_indices.insert(sim.base_indices.end(),{a0,c,b});
                    sim.base_indices.insert(sim.base_indices.end(),{b,c,d0});
                }
                previous=old;
            }
        }
    }
    const int count=int((design.quality==0?430.F:design.quality==1?800.F:1240.F)*l.density);
    const float factor=design.quality==0?1.38F:design.quality==2?.84F:1.F;
    std::array<int,12> occupied{};
    // Low discrepancy sequence. Increasing density appends roots, so edited
    // guide IDs do not move when a second pass fills in the part.
    const int border=int((200+100*design.quality)*std::min(l.density,1.35F));
    for (int i=0;i<count+border;++i) {
        const bool fringe=i>=count;
        const Id key=hash(seed+Id(i));
        const float a=fringe?(2*pi*(float(i-count)+noise(key+136))/border):
            2*pi*std::fmod(float(i)*.61803399F+noise(seed),1.F);
        const float edge=boundary(a);
        const float u=std::fmod(float(i)*.75487766F+noise(seed+1),1.F);
        const bool baby=fringe && l.form!=Form::crop && std::cos(a)>.33F;
        const float polar=fringe?edge-.048F*u+(baby?.043F:.021F)*noise(key+63):
            std::acos(1-u*(1-std::cos(edge)));
        const V d=direction(a,polar);
        const auto r=radial(d);
        if (r.weights==V(0) || clipped(r.point) || gap(l,r.point)<.9F) continue;
        const float side=sign(d.x);
        // Group along the comb, not by individual random seeds. Neighbouring
        // roots lift into the same crest and drift together towards its tip.
        const bool styled=l.form==Form::swept || l.form==Form::part || l.form==Form::loose;
        const float azimuth=std::atan2(d.x,std::max(-.6F,d.y));
        const float band=azimuth*22.F+.77F*std::sin(azimuth*8)+d.z*2.2F;
        const float ridge=.5F+.5F*std::cos(band);
        const float tuft=styled?glm::mix(noise(key),ridge,l.clump*.87F):noise(key);
        const float edge_dist=(edge-polar)*90;
        const float top=smooth(.32F,.78F,d.y);
        const bool buzz=l.undercut && r.point.y<38.F+8*d.z;
        const float fade=glm::mix(.34F,1.F,smooth(0,26,edge_dist));
        const float separation=gap(l,r.point);
        const int lane=lane_of(l,r.point.x);
        Guide g;
        g.root=r; g.id=fringe?50000U+Id(i-count):Id(i); g.lane=lane;
        g.variation=noise(key+5);
        g.weight=buzz?.3F:1.F;
        const float width_factor=glm::mix(.49F,1.F,smooth(0,12,separation));
        g.width=(fringe?1.7F+1.3F*tuft:buzz?7.F:7.2F+3*tuft)*l.width*fade*factor*width_factor;
        if (baby) g.width*=1.74F;
        g.taper=.43F+noise(key+23)*.36F;
        const bool stray=noise(key+14)<l.flyaways;
        const float h=(l.lift*(.53F+(.79F-.19F*l.clump)*tuft)+1.7F)*
            glm::mix(.31F,1.F,top)*glm::mix(.41F,1.F,smooth(0,10,separation));
        const V normal=unit(d/sim.radii);
        g.points.push_back(r.point+.26F*normal);
        const float temple=smooth(.58F,.84F,std::abs(d.x))*smooth(.52F,.05F,d.y)*smooth(-.25F,.24F,d.z);
        if (gather && !buzz && temple<.6F) {
            ++occupied[lane];
            V dest=tie_direction(l,lane);
            if (l.woven && l.form==Form::braid) {
                // Neighbouring locks feed the same crossover. Shift opposite
                // sides by half a link so each plait picks up alternate roots.
                const float x=lane_x(l,lane)/82.F;
                const float phase=d.x>x?.5F:0.F;
                const float step=l.pitch/295.F;
                float raw=std::atan2(-d.z,std::max(.14F,d.y))+.33F+.21F*std::abs(d.x-x);
                if (d.z<0) raw=glm::mix(raw,2.06F,smooth(.06F,-.61F,d.y));
                const float snap=(std::round(raw/step-phase)+phase)*step;
                const float turn=glm::clamp(glm::mix(raw,snap,.76F*l.clump),-.73F,2.13F);
                dest=unit(V(lane_x(l,lane)/82.F,std::cos(turn),-std::sin(turn)));
            }
            const float theta=std::acos(glm::clamp(glm::dot(d,dest),-.999F,.999F));
            const int n=std::clamp(int(5+theta*6),5,24);
            const V cross=unit(glm::cross(d,dest));
            // A great circle between the forehead and a low tie may
            // pass through the face. Route frontal locks over the crown
            // with a spherical Bezier arc, blending into the shorter paths
            // from the occiput. Keep a real cross-section inside the tie.
            const float route=l.woven?0.F:smooth(-.23F,.28F,d.z);
            const auto crown=unit(V(d.x*1.37F,std::max(.35F,d.y*1.34F),-.19F));
            const auto dst_side=unit(glm::cross(dest,up),{1,0,0});
            const auto dst_up=unit(glm::cross(dst_side,dest));
            // Comb into bundles around the axis of the tie. A smooth
            // progression of lift and twist breaks up the specular ring
            // that a perfectly radial gather would produce.
            const float bearing=std::atan2(glm::dot(d,dst_side),glm::dot(d,dst_up));
            const float cluster=11.F*bearing+1.03F*std::sin(4.F*bearing);
            const float tuft_gain=l.woven || fringe?0.F:.72F*l.clump*smooth(.21F,1.32F,theta)
                *glm::mix(1.F,.22F,smooth(-.31F,.42F,d.z));
            g.lean+=.34F*tuft_gain*std::sin(cluster);
            const float r_tie=std::min(l.radius,51.F/l.lanes);
            const auto fan=unit(dst_side*d.x+dst_up*(d.y+.30F*d.z),dst_up);
            const int segments=fringe?std::min(n,4):n;
            for (int j=1;j<=segments;++j) {
                const float t=float(j)/n;
                const float curve=std::sin(pi*t);
                V dir=arc(d,dest,t);
                if (route>0) {
                    const auto via=arc(arc(d,crown,t),arc(crown,dest,t),t);
                    dir=unit(glm::mix(dir,via,route),via);
                }
                const float around=(1-top)*smooth(.15F,.82F,d.z);
                dir=unit(dir+curve*V(side*.26F*around+l.sweep*.25F,.22F*around,0)
                         +cross*((l.curl*.01F*std::sin(t*2*pi*l.turns)
                            +tuft_gain*(.153F*std::sin(3.F*bearing+4.2F*t)-.051F*std::sin(cluster)))*curve));
                if (dir.y<.09F && std::abs(dir.z)<.3F) dir=unit(V(dir.x,.09F,dir.z));
                const auto m=radial(dir);
                const float puff=l.woven?h:h*(1.F+.44F*top*smooth(-.3F,.67F,d.z));
                const float bundled=tuft_gain*(.41F+.76F*std::cos(cluster+.78F*std::sin(4.F*t)));
                const float bulge=(fringe?1.5F:puff*(1.F+bundled))*std::pow(std::max(curve,0.F),.81F);
                const auto out=unit(dir/sim.radii);
                V p=(m.weights==V(0)?sim.center+dir*sim.radii:m.point)+out*(2+bulge+
                    t*t*r_tie*(l.woven?.44F:.79F));
                if (!l.woven) p+=fan*(r_tie*(.44F+.47F*tuft)*smooth(.59F,1,t));
                if (stray && !fringe) p+=out*curve*(1.5F+1.8F*tuft);
                g.points.push_back(p);
            }
        } else if (l.form==Form::loose && !fringe && !buzz && l.path.empty()) {
            // Draped locks share a parting and fall into neighbouring angular
            // sectors. Use distance below the crown for the wave phase. That
            // keeps the pattern continuous across roots at different heights.
            const float split=sign(r.point.x-l.part*46.F);
            const float direction_side=d.z<-.45F?side:split;
            const float a0=std::atan2(d.z,std::max(.04F,std::abs(d.x)));
            const float raw=glm::mix(a0,glm::clamp(1.28F*d.z-.22F,-1.55F,.65F),smooth(.02F,.86F,d.y));
            const float sector=std::round((raw+.035F)*6.7F)/6.7F-.035F;
            const float angle=glm::mix(raw,sector,.32F*l.clump)+.08F*l.sweep+
                              (noise(key+22)-.5F)*.055F;
            const V radial_dir{direction_side*std::cos(angle),0,std::sin(angle)};
            const V around=unit(glm::cross(up,radial_dir));
            const float head_turn=std::acos(glm::clamp(glm::dot(d,radial_dir),-.9999F,1.F));
            const float along_head=std::max(1.F,head_turn*94.F*smooth(-.1F,.34F,d.y));
            const float depth=std::max(0.F,-r.point.y);
            const float front=smooth(.19F,.75F,d.z);
            const float length=std::max(2.F,std::min(l.length*(.95F+.11F*tuft),
                along_head+std::max(.035F*l.length,.57F*l.length-depth+
                10.F*std::cos(4.F*angle)+12.F*tuft-5.F*front+15.F*(noise(key+81)-.5F))));
            const float phase=angle*3.4F+direction_side*.63F+(1-l.clump)*pi*(noise(key+91)-.5F);
            const float height=std::max(1.F,l.lift*(.39F+.61F*smooth(-.11F,.64F,d.y))*
                (.59F+.67F*tuft)+(stray?4.2F:1.1F));
            const int steps=std::clamp(int(5+length/11+std::abs(l.turns)*2),5,48);
            g.width*=glm::mix(.65F,1.31F,smooth(-.05F,.50F,d.y));
            g.taper=.72F+.14F*noise(key+23);
            for (int j=1;j<=steps;++j) {
                const float t=float(j)/steps, dist=t*length;
                const float turn=std::min(1.F,dist/along_head);
                const float drop=std::max(0.F,dist-along_head);
                const auto center_dir=arc(d,radial_dir,turn);
                const auto outside=unit(center_dir/sim.radii);
                const float outward=smooth(0.F,std::min(49.F,.66F*length),dist);
                const auto outer=sim.center+sim.radii*center_dir;
                const auto base=glm::mix(r.point,outer,smooth(-.12F,.32F,d.y));
                const auto offset=(r.point-(sim.center+sim.radii*d))*(1.F-turn);
                const float waves=(drop+depth-(1.F-turn)*along_head)*2*pi*l.turns/std::max(50.F,l.length);
                const float curl=l.curl*outward*smooth(.15F,.86F,turn);
                const float wave=std::sin(waves+phase);
                const float fan=(.71F+.29F*std::sin(3.4F*t))*height;
                const float ends=smooth(.72F,1.F,t);
                const float root_volume=fan*(.85F+.15F*smooth(.05F,.86F,turn))*outward;
                V p=base+offset*smooth(-.12F,.32F,d.y)-up*drop;
                const float lift=(1-turn)*front*outward;
                p+=outside*(1.4F+root_volume+curl*(.55F*wave-.39F*ends)+lift*7.2F);
                p.y+=lift*(8.F-5.F*tuft);
                p+=around*(curl*(.44F*std::cos(waves+phase)+.28F*ends));
                p.z+=(-.14F+front*.19F)*drop+front*7.F*std::sin(t*pi);
                g.points.push_back(p);
            }
        } else {
            float len=l.length*(.80F+.35F*noise(key+51));
            const bool tight_side=l.form==Form::part && (r.point.x-l.part*46.F)*l.part>0;
            if (l.form==Form::part) len*=glm::mix(.21F,1.F,top);
            if (l.form==Form::swept) len*=glm::mix(.43F,1.F,top);
            if (l.form==Form::crop) len*=glm::mix(.35F,1.F,top);
            if (gather) len=32+tuft*10;
            if (fringe) len=std::min(len,8+tuft*20);
            if (l.form!=Form::loose) len*=glm::mix(.45F,1.F,smooth(-.65F,.33F,d.y));
            len=glm::mix(len,std::min(len,9+10*tuft),temple);
            if (buzz) len=5+3*tuft;
            const float over_ear=smooth(.66F,.93F,std::abs(d.x))*smooth(.52F,.05F,d.y)*
                smooth(.53F,.18F,std::abs(d.z+.07F));
            if (l.form!=Form::loose) len=glm::mix(len,std::min(len,3+10*tuft),over_ear);
            len*=glm::mix(.68F,1.F,fade);
            const int n=std::clamp(int(4+len/15+std::abs(l.curl)*.25F),3,42);
            const float wave_phase=(noise(key+32)-.5F)*(1-l.clump)*3+azimuth*3.2F;
            V dir=d;
            V tangent={0,0,-1};
            for (int j=1;j<=n;++j) {
                const float t=float(j)/n;
                const float k=glm::clamp(t*len/85.F,0.F,1.F);
                const float flare=(tuft-.5F)*(1-l.clump)*.72F;
                V flow{l.sweep*top+flare,glm::mix(-1.F,.9F,top)*smooth(-.45F,.75F,dir.z)
                       -.72F*smooth(.2F,-.5F,dir.z),-.87F};
                if (styled) {
                    const auto bend=(l.sweep*(.35F+.87F*t)+flare)*top;
                    flow=V(bend, .35F*top*smooth(-.4F,.8F,dir.z)-.73F*smooth(.09F,-.7F,dir.z),-1.2F);
                    const auto flank=unit(glm::cross(dir,V(0,0,-1)),{1,0,0});
                    flow+=flank*(l.clump*.13F*std::sin(band)*std::cos(t*pi));
                }
                if (l.form==Form::part && top>.01F) {
                    const float split=sign(r.point.x-l.part*46);
                    flow.x=split*(.46F+.77F*std::abs(l.sweep))*top*(1-.44F*t)+flare;
                    flow.z=(tight_side?-.92F:-.71F)-.6F*t;
                }
                if (l.form==Form::crop) {
                    const auto crown=unit(V(.18F+.34F*l.part,.83F,-.52F));
                    flow=dir-crown+V(l.sweep*.45F+flare*.56F,0,0);
                    flow+=glm::cross(dir,crown)*(l.whorl*smooth(1.05F,.1F,glm::length(flow)));
                }
                if (l.form==Form::loose) flow=V(.9F*sign(r.point.x-l.part*46)+flare,-1,-.39F);
                if (buzz) flow=V(0,-1,-.24F);
                tangent=unit(flow-dir*glm::dot(flow,dir),tangent);
                const float advance=len/n;
                V next=unit(dir+tangent*(advance/96.F));
                if (l.form!=Form::loose && next.z>0 && next.y<.47F && next.y<dir.y && top>.55F)
                    next=unit(V(next.x,dir.y,next.z-.04F));
                if (l.form!=Form::loose && std::abs(next.z)<.33F && dir.y>.04F)
                    next=unit(V(next.x,std::max(next.y,.125F),next.z));
                const float free=std::max(temple,smooth(.08F,-.27F,next.y));
                if (l.form!=Form::loose && next.x*next.x>.79F && std::abs(next.z+.07F)<.25F)
                    next=unit(V(next.x,std::max(next.y,.049F),next.z));
                const auto m=radial(next);
                const V out=unit(next/sim.radii);
                const float envelope=styled?std::pow(std::max(0.F,std::sin(pi*t*.99F)),.70F):
                                             std::sin(pi*t*.97F);
                const bool combed=l.form==Form::swept || l.form==Form::part;
                const float puff=(buzz?1.F:fringe?1.6F:h)*envelope*(combed?1-.45F*l.clump:1)*
                    (tight_side?.64F:1.F);
                const float wave=(fringe?.07F:glm::mix(.16F,combed?.52F:1.F,top))*l.curl*
                    std::sin(t*l.turns*2*pi+wave_phase)*std::sin(t*pi*.93F);
                const float lift=1.6F+puff+(stray?3.6F*k*envelope:0);
                V p=(m.weights==V(0)?sim.center+next*sim.radii:m.point)+out*std::max(1.F,lift+wave*.35F);
                p+=unit(glm::cross(out,tangent),{1,0,0})*(buzz?0.F:wave);
                if (free>0) {
                    const auto drop=g.points.back()+unit(V(.06F*side,-1,-.1F+l.sweep*.2F))*advance;
                    p=glm::mix(p,drop,free);
                    if (l.form!=Form::loose && std::abs(p.z-sim.center.z+7)<23 && std::abs(p.x)>62)
                        p.y=std::max(p.y,3.7F);
                }
                if (!l.path.empty()) p=glm::mix(p,g.points.front()+along(l.path,t)-l.path.front(),.96F);
                g.points.push_back(p);
                dir=next;
            }
        }
        if (!buzz && (fringe || temple>=.52F)) g.weight=.38F;
        if (!buzz && l.form!=Form::loose && l.path.empty()) {
            // Tight side sections and tapered napes are resolved by the
            // direction map. Keep free lengths and the upper silhouette.
            const auto dep=glm::clamp(edge_dist/std::max(1.F,l.fade),0.F,1.F);
            const auto cover=smooth(-19.F,42.F,r.point.y)*glm::mix(.16F,1.F,dep);
            const float keep=gather?glm::mix(.13F,1.F,smooth(-56.F,12.F,r.point.y)):
                glm::mix(.03F,1.F,cover);
            if (r.point.y<25 && (temple>=.35F || fringe || r.point.y<0 || !gather) &&
                noise(key+12)>keep) g.cards=false;
            if (r.point.y<2 && (fringe || r.point.z<-100 || temple>.3F)) g.cards=false;
            if (r.point.y<25 && !gather) g.width*=.4F+.6F*cover;
            if (styled && (r.point.y<-9 || temple>.45F || (r.point.y<20 && top<.14F && edge_dist<9)))
                g.cards=false;
            if (styled && fringe) g.width*=.65F;
        }
        settle(std::move(g));
    }
    if ((l.form==Form::swept || l.form==Form::part) && l.length>31 && l.path.empty() &&
        l.clump>.08F && l.density>.05F) {
        // The part and temples feed overlapping curved locks. A group of
        // neighbouring strips shares a centreline, with a convex cross-section
        // and a small twist. This gives the highlight a continuous path over
        // the crest even as the fine shafts separate near its tip.
        const bool part=l.form==Form::part;
        const int across=3+design.quality;
        const int sections=14;
        for (int i=0;i<sections;++i) {
            const auto group=hash(seed+80000U+Id(i));
            if (noise(group+55)>std::min(1.F,l.density*1.85F)) continue;
            const float angle=((i+.5F)/sections-.5F)*2.42F+.029F*(noise(group+30)-.5F);
            const float temple=smooth(.53F,1.14F,std::abs(angle));
            const float edge=std::min(1.30F,boundary(angle));
            const V anchor=direction(angle,edge-.038F);
            const float half=std::atan2(anchor.x,anchor.y);
            const float split=sign(anchor.x*sim.radii.x-l.part*46);
            const bool tight_side=part && l.part*split>0;
            const float side=part?split:std::sin(angle*1.35F);
            const float outward=part?(.37F+.30F*std::abs(l.sweep))*(1-.76F*temple)*(tight_side?.60F:1.19F):
                .24F+.074F*std::cos(i*2.13F);
            const float p=glm::mix(.47F,.83F,noise(group+5));
            const float height=glm::mix(1.F-std::abs(.48F*angle),.46F,temple)*l.lift*
                (.96F+.31F*noise(group+1))*smooth(.08F,.52F,l.clump)*(tight_side?.55F:1.F);
            const float reach=l.length*glm::mix(1.18F,.88F,temple)*(.86F+.21F*noise(group+11));
            for (int j=0;j<across;++j) {
                const auto key=hash(group+Id(j));
                const float q=2.F*float(j)/(across-1)-1.F;
                const float initial=angle+.110F*q;
                const auto start=direction(initial,std::min(1.30F,boundary(initial))-.042F-.05F*noise(key+7));
                const auto root=radial(start);
                if (root.weights==V(0) || clipped(root.point) || gap(l,root.point)<1.1F ||
                    (l.undercut && root.point.y<38+8*start.z)) continue;
                Guide g;
                g.root=root;
                g.id=80000U+Id(i)*32U+Id(j);
                g.variation=.57F*noise(group+6)+.43F*noise(key+2);
                g.width=(8.7F+3.1F*noise(group+7))*l.width*factor;
                g.taper=.54F+.16F*noise(key);
                g.points.push_back(root.point+.26F*root.normal);
                const int n=std::clamp(int(reach/9)+6,8,36);
                const float length=reach*(1.F-.095F*q*q+.056F*noise(key+15));
                const float from=std::atan2(start.x,start.y);
                const float az=std::asin(start.z);
                for (int k=1;k<=n;++k) {
                    const float u=float(k)/n;
                    const float ramp=smooth(0,.36F,u);
                    const float shape=std::max(0.F,std::sin(pi*std::pow(u,.81F)));
                    const float swing=l.curl*.014F*shape*std::sin((u*l.turns*2.F+p)*pi);
                    float theta=half+side*(outward*std::sin(u*pi*.66F)+swing*(.56F+temple))+
                        (part?0.F:l.sweep*(1-temple)*u)+q*.112F*(1-.51F*u);
                    theta=glm::mix(from,glm::clamp(theta,-1.39F,1.39F),ramp);
                    const float sweep=part?(tight_side?1.12F:.84F):1.F;
                    const float phi=std::max(-1.42F,az-length*.0102F*sweep*u*(.61F+.39F*ramp)+.025F*q*shape);
                    const V dir(std::sin(theta)*std::cos(phi),std::cos(theta)*std::cos(phi),std::sin(phi));
                    const auto fitted=radial(dir);
                    const V out=unit(dir/sim.radii);
                    const V base=fitted.weights!=V(0)?fitted.point:sim.center+dir*sim.radii;
                    const float arch=1-.33F*q*q+.14F*q*std::sin(5*u+i);
                    const float roll=height*std::pow(shape,.74F)*arch;
                    const float detail=std::sin(2*pi*u+noise(key+6))*shape;
                    const V pos=base+out*std::max(.24F,1.48F+roll+detail);
                    g.points.push_back(pos);
                }
                settle(std::move(g));
            }
        }
    }
    if (l.form==Form::braid && l.woven && l.lanes>=2 && !l.undercut &&
        l.clump>.08F && l.density>.05F && l.path.empty()) {
        // Side sections are picked up at successive braid crossings. The
        // temple and nape need longer locks on top of the short radial roots.
        constexpr int groups=13;
        const int across=3+design.quality;
        for (int half=0;half<2;++half) {
            const int lane=half?l.lanes-1:0;
            const float side=half?1.F:-1.F;
            const V tie=tie_direction(l,lane);
            const float stop=std::atan2(-tie.z,tie.y);
            const float x=lane_x(l,lane)/82.F;
            for (int i=0;i<groups;++i) {
                const auto group=hash(seed+60000U+Id(i+groups*half));
                if (noise(group+81)>std::min(1.F,l.density*1.85F)) continue;
                const float f=float(i)/(groups-1);
                const float az=glm::mix(.43F,2.63F,f)+.043F*(noise(group+7)-.5F);
                const float step=l.pitch/295.F;
                const float target=glm::mix(-.39F,stop-.05F,f+.093F*std::sin(pi*f));
                const float pick=glm::mix(target,std::round(target/step)*step,.76F*l.clump);
                const float puff=glm::mix(.42F,1.F,std::sin(pi*f))*(3.8F+.77F*l.lift)*
                    (.87F+.28F*noise(group+12))*smooth(.08F,.49F,l.clump);
                for (int j=0;j<across;++j) {
                    const float q=2.F*j/(across-1)-1.F;
                    const auto key=hash(group+Id(j));
                    const float a=side*(az+.135F*q);
                    const float edge=boundary(a)-.059F-.068F*noise(key+7);
                    // Sweep above the helix. Starting at the bottom of a
                    // sideburn instead would span the exposed temple.
                    const float ear=smooth(.94F,1.17F,std::abs(a))*smooth(2.16F,1.83F,std::abs(a));
                    const V d=direction(a,glm::mix(edge,std::min(edge,1.34F+.04F*q),ear));
                    const auto r=radial(d);
                    if (r.weights==V(0) || clipped(r.point) || gap(l,r.point)<2.2F) continue;
                    const float turn=std::min(stop,pick+.037F*q);
                    const V dest=unit(V(x,std::cos(turn),-std::sin(turn)));
                    const V via=unit(V(d.x*.84F+x*.45F,std::max(d.y+.38F,.16F),d.z*.43F+dest.z*.65F));
                    Guide g;
                    g.id=60000U+Id(i+groups*half)*32U+Id(j);
                    g.lane=lane;
                    g.root=r;
                    g.width=(9.F+4.F*noise(group+14))*l.width*factor;
                    g.variation=.58F*noise(group+5)+.42F*noise(key+6);
                    g.taper=.74F;
                    g.points.push_back(r.point+.26F*r.normal);
                    constexpr int segments=15;
                    for (int k=1;k<=segments;++k) {
                        const float t=float(k)/segments;
                        const float arch=std::sin(pi*t);
                        const V curve=arc(arc(d,via,t),arc(via,dest,t),t);
                        const V dir=unit(glm::mix(arc(d,dest,t),curve,.40F+.19F*q));
                        const V out=unit(dir/sim.radii);
                        const auto fit=radial(dir);
                        const V base=fit.weights==V(0)?sim.center+dir*sim.radii:fit.point;
                        const float height=puff*(1-.23F*q*q)*std::pow(std::max(0.F,arch),.70F);
                        g.points.push_back(base+out*std::max(.55F,1.2F+height+std::min(6.F,l.radius*.34F)*t*t));
                    }
                    settle(std::move(g));
                }
            }
        }
    }
    if (l.form==Form::loose && l.length>75 && !l.undercut && l.path.empty()) {
        // Shorter interior locks wrap the back of the skull. The outer
        // waves can separate while turning without exposing the nape.
        const int fill=int((42+18*design.quality)*std::min(1.6F,l.density));
        for (int i=0;i<fill;++i) {
            const auto key=hash(seed+70000U+Id(i));
            const float a=pi+((float(i)+noise(key)*.24F)/fill-.50F)*3.89F;
            const auto dir=direction(a,1.18F+.17F*noise(key+2));
            const auto r=radial(dir);
            if (r.weights==V(0) || clipped(r.point)) continue;
            const V out=unit(V(dir.x,0,dir.z));
            const V side=glm::cross(up,out);
            Guide g;
            g.root=r;
            g.id=70000U+Id(i);
            g.width=l.width*(14.F+5.F*noise(key+4))*factor;
            g.weight=.63F;
            g.taper=.77F;
            g.variation=noise(key+6);
            const float drop=l.length*(.36F+.105F*noise(key+5));
            for (int j=0;j<=16;++j) {
                const float t=j/16.F;
                const auto tilt=unit(out+V(0,dir.y*(1-smooth(0,.31F,t)),0));
                const auto target=sim.center+tilt*sim.radii;
                const float k=smooth(0,.30F,t);
                const float twist=l.curl*std::sin(t*l.turns*4.3F+2.75F*a);
                V p=glm::mix(r.point,target,k);
                p.y-=t*drop;
                p+=out*(.28F+k*(4.2F+.08F*twist)-smooth(.53F,1.F,t)*11.F);
                p+=side*(t*(twist*.22F+5.F*l.sweep));
                g.points.push_back(p);
            }
            settle(std::move(g));
        }
    }
    if (l.path.empty() && !l.undercut && l.clump>.15F && l.density>.05F) {
        if (l.form==Form::loose && l.length>115) framing_locks();
        if (l.form==Form::swept && l.length>68) swept_locks();
    }
    if (gather) for (int lane=0;lane<l.lanes;++lane) {
        if (!occupied[lane]) continue;
        const V target=tie_direction(l,lane);
        const auto anchor=radial(target);
        if (anchor.weights!=V(0)) bundle(lane,target,anchor);
    }
}

void Solver::bundle(int lane,V d,Root anchor) {
    const auto& l=design.layers[layer];
    const auto rear=unit(d/sim.radii);
    const float rad=std::min(l.radius,51.F/l.lanes);
    V start=anchor.point+rear*(2+rad*(l.woven?.62F:.70F));
    if (l.form==Form::ponytail) start+=rear*(rad*.31F*smooth(.24F,.92F,l.tie));
    const float side=sign(d.x);
    const V right=unit(glm::cross(rear,up),{1,0,0});
    const V vertical=unit(glm::cross(right,rear));
    Guide g;
    g.lane=lane;
    g.root=anchor;
    g.width=rad;
    g.id=100000U+Id(lane)*1000U;
    if (l.form==Form::braid) g.type=Guide::Type::weave;
    else if (l.form==Form::bun) g.type=Guide::Type::knot;
    else g.type=Guide::Type::tail;
    if (l.woven && l.form==Form::braid) {
        const float stop=std::atan2(-d.z,d.y);
        for (int i=0;i<44;++i) {
            const float t=i/44.F;
            const float angle=glm::mix(-.795F,stop,t);
            const auto dir=unit(V(glm::mix(lane_x(l,lane)/82.F,d.x/std::max(.15F,glm::length(glm::vec2(d.y,d.z))),t),
                                  std::cos(angle),-std::sin(angle)));
            auto root=radial(dir);
            if (root.weights==V(0)) continue;
            g.points.push_back(root.point+unit(dir/sim.radii)*(1.4F+rad*(.08F+.64F*smooth(0,.49F,t))));
        }
        // Let the plait peel off the occipital curve before the nape.
        // Joining a vertical tail directly to the last scalp normal makes
        // a hard corner and can fold the whole cross-section into the neck.
        if (l.path.empty() && g.points.size()>=8 && l.tie<0) {
            const auto first=g.points.size()-8;
            const float offset=glm::clamp(start.z-g.points[first].z+1.F,0.F,rad*1.65F);
            for (std::size_t j=0;j<8;++j) {
                const float t=float(j)/8;
                g.points[first+j].z-=offset*t*t;
            }
            start.z-=offset;
        }
        g.attached_points=Id(g.points.size()+1);
    }
    const int n=std::clamp(int(10+l.length/7),12,112);
    for (int i=0;i<=n;++i) {
        const float t=float(i)/n;
        V p=start;
        if (!l.path.empty()) p+=along(l.path,t)-l.path.front();
        else if (l.form==Form::bun) {
            const float theta=t*2*pi*(1.25F+l.length/190.F);
            p+=rear*(t*rad*1.20F)+rad*(right*std::sin(theta)+vertical*std::cos(theta))*std::sin(pi*.95F*t);
        } else if (l.form==Form::braid && l.tie<0) {
            const float reach=l.length*t;
            const float sway=l.curl*(std::sin(t*l.turns*2*pi+lane*.22F)-std::sin(lane*.22F));
            // Woven plaits already stand off the nape where their
            // attached run peels off. Do not apply that offset twice.
            const float back=l.woven?.085F+.032F*t:.15F+.057F*t;
            p+=V(l.sweep*.58F,-.971F,-back)*reach;
            p+=right*(sway*smooth(0,.34F,t));
            if (l.woven) p.x+=side*4.5F*smooth(0,.46F,t);
            p.z-=std::min(40.F,l.length*(l.woven?.14F:.22F))*smooth(.53F,1.F,t);
        } else {
            const float elevated=smooth(0,.85F,l.tie);
            p+=V(side*.045F+l.sweep*.58F,-1.F,-.035F)*l.length*t*(1-.27F*elevated);
            p+=V(0,.52F+elevated*.41F,-.31F-elevated*.44F)*l.length*t*(1-t);
            if (l.form==Form::ponytail)
                p.y+=elevated*std::min(l.length,128.F)*t*(.17F+.61F*(1-t));
            p.z-=std::min(85.F,l.length)*t*(.20F+elevated*.84F);
            p+=right*(l.curl*std::sin(t*l.turns*2*pi+((lane%2)?.22F:0.F)));
            if (l.woven) p.x+=side*(5.F*std::sin(t*4.2F)+2.7F*t);
        }
        g.points.push_back(p);
    }
    settle(std::move(g));
}
} // namespace nane::hair
