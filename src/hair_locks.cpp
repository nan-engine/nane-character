#include "hair_solver.hpp"

#include <algorithm>
#include <cmath>

namespace nane::hair {
namespace {
constexpr V up{0,1,0};
V slerp_unit(V a,V b,float t) {
    const auto angle=std::acos(glm::clamp(glm::dot(a,b),-.9999F,.9999F));
    return unit(a*std::sin((1-t)*angle)+b*std::sin(t*angle),a);
}
}

// The front two or three locks read separately in silhouette. Start each
// group along the actual part, sweep over the forehead and join the main
// curtain near the temple. All strips of a group share the same wave phase.
void Solver::framing_locks() {
    const auto& l=design.layers[layer];
    const int across=3+design.quality;
    const float fullness=smooth(.12F,.75F,l.clump);
    for (int hand=0;hand<2;++hand) for (int i=0;i<10;++i) {
        const auto group=hash(seed+90000U+Id(i+hand*10));
        if (noise(group+23)>std::min(1.F,1.85F*l.density)) continue;
        const float side=hand?-1.F:1.F;
        const float f=float(i)/9.F;
        const float front=smooth(.46F,0.F,f);
        const float elevation=glm::mix(.84F,-.57F,f)+.038F*noise(group+2);
        const float sweep=.67F-1.56F*f+.06F*l.sweep;
        const float phase=noise(group+1)*1.34F+f*4+side*.18F;
        const float loft=l.lift*(.87F+.23F*noise(group+3)+.14F*front)*fullness;
        for (int j=0;j<across;++j) {
            const float q=2.F*j/(across-1)-1.F;
            const Id id=90000U+Id(i+hand*10)*32U+Id(j);
            const auto key=hash(seed+id);
            const float lat=glm::clamp((l.part*46.F+side*(2.05F+2.15F*noise(key)))/sim.radii.x,-.84F,.84F);
            const float k=std::sqrt(1-lat*lat);
            const float a=elevation+.062F*q;
            const V start(lat,k*std::cos(a),k*std::sin(a));
            const auto r=radial(start);
            if (r.weights==V(0) || clipped(r.point) || (r.point.x-l.part*46.F)*side<.9F ||
                std::acos(start.y)>=boundary(std::atan2(start.x,start.z))) continue;
            const float az=sweep+q*.092F;
            const V end(side*std::cos(az),0,std::sin(az));
            const V cross=unit(glm::cross(up,end));
            const float span=97.F*std::acos(glm::clamp(glm::dot(start,end),-.999F,.999F));
            const float length=std::min(l.length*(1.06F+.07F*noise(group+6)),
                span+l.length*(.43F+.09F*noise(group+4))) * (1-.025F*q*q+.034F*noise(key+1));
            const int n=std::clamp(int(length/7.F)+7,10,48);
            Guide g;
            g.id=id;
            g.root=r;
            g.width=l.width*(9.F+3.F*noise(key+8))*fullness;
            g.taper=.61F+.18F*noise(key+5);
            g.variation=.32F*noise(key+11)+.68F*noise(group+7);
            g.lean=q*.44F*side;
            g.points.push_back(r.point+r.normal*.18F);
            for (int b=1;b<=n;++b) {
                const float t=float(b)/n, dist=t*length;
                const float turn=std::min(1.F,dist/span);
                const float drop=std::max(0.F,dist-span);
                const float lifted=std::sin(std::min(1.F,dist/58.F)*pi*.5F);
                const V dir=slerp_unit(start,end,turn);
                const V normal=unit(dir/sim.radii);
                const V base=sim.center+sim.radii*dir+
                    (r.point-(sim.center+sim.radii*start))*(1-turn);
                const float angle=(dist-span)*2*pi*l.turns/l.length+phase;
                const float curl=l.curl*lifted*smooth(.20F,.84F,turn);
                const float arch=lifted*(1-.22F*q*q)*(.82F+.23F*std::sin(t*pi));
                const float ends=smooth(.64F,1.F,t);
                V p=base-up*drop+normal*(.62F+arch*loft+curl*(.59F*std::sin(angle)-.36F*ends));
                p+=cross*(curl*(.47F*std::cos(angle)+.32F*ends));
                p.z+=front*11.F*std::sin(pi*t)-drop*(.125F-.09F*front);
                p.y+=front*5.3F*std::sin(pi*turn);
                g.points.push_back(p);
            }
            settle(std::move(g));
        }
    }
}

// Long swept styles wrap the occiput in overlapping, slightly twisted
// locks. Trace the upper part on the skull. Release the last centimetres
// at the nape so the ends feather instead of outlining the head mesh.
void Solver::swept_locks() {
    const auto& l=design.layers[layer];
    const float fullness=smooth(.12F,.71F,l.clump)*smooth(54.F,110.F,l.length);
    const int across=3+design.quality;
    for (int band=0;band<2;++band) for (int i=0;i<17;++i) {
        const auto group=hash(seed+91000U+Id(i+band*17));
        if (noise(group+20)>std::min(1.F,l.density*1.76F)) continue;
        const float angle=(i-8.F)*.167F+.06F*(noise(group)-.5F);
        const float temple=smooth(.77F,1.32F,std::abs(angle));
        const float f=std::sin(angle);
        const float phi=(band?.96F:-.32F)+.14F*noise(group+1)-temple*.14F;
        const float length=l.length*(band?1.25F:1.15F)*(.86F+.27F*noise(group+6));
        const float loft=l.lift*fullness*(.76F+.30F*noise(group+2))*(1-.38F*temple)*(band?.65F:1.F);
        const float phase=noise(group+4)*1.73F+2.3F*angle;
        for (int j=0;j<across;++j) {
            const float q=2.F*j/(across-1)-1.F;
            const Id id=91000U+Id(i+band*17)*32U+Id(j);
            const auto key=hash(seed+id);
            const float theta=angle+.093F*q;
            // Parameterize the back around the skull's horizontal axis.
            const float x=std::sin(theta)*(band?.89F:1.F);
            const float above=std::sqrt(std::max(0.F,1.F-x*x));
            const V head(x,above*std::cos(phi),-above*std::sin(phi));
            auto r=radial(head);
            if (r.weights==V(0) || clipped(r.point)) continue;
            Guide g;
            g.id=id;
            g.root=r;
            g.width=(9.1F+1.9F*noise(key+8))*l.width;
            g.taper=(band?.58F:.51F)+.14F*noise(key+5);
            g.variation=.37F*noise(key+7)+.63F*noise(group+9);
            g.lean=q*.47F;
            g.points.push_back(r.point+r.normal*.25F);
            const int segments=std::clamp(7+int(length/7),10,32);
            for (int b=1;b<=segments;++b) {
                const float t=float(b)/segments;
                const float arch=std::max(.0F,std::sin(t*pi));
                const float swish=l.curl*.018F*std::sin(2*pi*t*l.turns*.72F+phase);
                const float distance=t*length*(.96F+.07F*noise(key+5));
                const float k=glm::clamp(distance/(band?111.F:140.F),0.F,1.F);
                const float along=phi+distance*.0103F*(1.F+(band?.15F:.46F)*temple);
                // Move along the angular coordinate. Clamping x near a
                // pole folds a whole bundle into the same point above
                // the ear and can reverse adjacent segments.
                const float longitude=std::asin(x*(1.F-(band?.19F:.34F)*k));
                const float lateral=longitude+(arch*(swish*.92F+.059F*f)+
                    l.sweep*.27F*smooth(0.F,1.F,t)+.038F*q*arch)*(1-.46F*temple);
                const float excess=std::max(0.F,std::abs(lateral)-1.016F);
                const float limit=std::copysign(1.016F+.191F*(1-std::exp(-excess/.191F)),lateral);
                const float theta_out=glm::mix(lateral,excess>0?limit:lateral,smooth(0,.39F,t));
                const float xx=std::sin(theta_out),yy=std::cos(theta_out);
                const float release=2.12F-.17F*temple+.061F*std::sin(phase);
                const float turn=std::min(release,along);
                const V dir(xx,yy*std::cos(turn),-yy*std::sin(turn));
                const auto at=radial(dir);
                const V pos=at.weights!=V(0)?at.point:sim.center+sim.radii*dir;
                const V n=unit(dir/sim.radii);
                const float twist=1-.34F*q*q+.16F*q*std::cos(6.F*t+phase);
                const float lift=loft*std::pow(arch,.65F)*twist*(1+.14F*std::sin(phase+7.F*t));
                V p=pos+n*(1.F+lift+2.1F*t);
                const float tail=std::min(.72F,std::max(0.F,along-release));
                p.y-=tail*78.F;
                p.x+=tail*(21.F*std::sin(phase)+5.F*q);
                p.z+=tail*(31.F+12.F*std::sin(phase))+4.5F*t*std::sin(phase)*arch;
                g.points.push_back(p);
            }
            settle(std::move(g));
        }
    }
}
} // namespace nane::hair
