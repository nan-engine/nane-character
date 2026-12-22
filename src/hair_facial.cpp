#include "hair_solver.hpp"

#include <algorithm>
#include <cmath>

namespace nane::hair {
Root Solver::eyelid(float x,bool lower) const {
    // Find the transition between socket and outer skin at each sample.
    // Eyeballs and eyelid rims are not symmetric on fitted portraits.
    const float dx=std::abs(x)-eye_x;
    const float eye_z=std::sqrt(std::max(0.F,14.2F*14.2F-dx*dx));
    const float direction=lower?-1.F:1.F;
    const float extent=std::sqrt(std::max(.08F,1-dx*dx/184.F));
    const float center=-1.2F+.04F*dx;
    float a=center, b=center+direction*9;
    for (int k=0;k<7;++k) {
        const float middle=.5F*(a+b);
        const auto p=front(x,middle);
        if (p.weights!=V(0) && p.point.z>eye_z-.65F) b=middle;
        else a=middle;
    }
    const float expected=center+direction*(lower?4.5F:4.1F)*extent;
    const float y=glm::clamp(b,expected-1.65F,expected+1.65F);
    return front(x,y+direction*.36F);
}

void Solver::facial() {
    const auto& l=design.layers[layer];
    const bool brow=l.zone==Zone::brows;
    const bool lash=l.zone==Zone::upper || l.zone==Zone::lower;
    const bool lower=l.zone==Zone::lower;
    const bool lip=l.zone==Zone::moustache;
    const bool chin=l.zone==Zone::chin;
    const bool sideburn=l.zone==Zone::sideburns;
    const bool short_hair=l.length<3;
    const float quality=design.quality==0?.62F:design.quality==2?1.35F:1.F;
    const int count=int(quality*l.density*(brow?285:lash?(lower?80:172):lip?200:chin?200:sideburn?168:920));
    for (int i=0;i<count;++i) {
        const auto k=hash(seed+Id(i));
        const float side=(i%2)?-1.F:1.F;
        // Pair the two sides before adding independent jitter.
        const int pair=i/2;
        const float u=std::fmod(float(pair)*.75487766F+noise(seed)+.017F*noise(k+31),1.F);
        const float v=std::fmod(float(pair)*.56984029F+noise(seed+Id(i%2))+.041F*noise(k),1.F);
        const float jitter=noise(k+1)-.5F;
        float length=l.length*(.76F+.39F*noise(k+2));
        float coverage=1;
        float width=(l.thickness*.001F)*l.width*(.82F+.38F*noise(k+3))/std::sqrt(quality);
        V flow{},curl{};
        Root r;
        if (brow) {
            const float x=eye_x-20.F+40.8F*u;
            const float arch=std::sin(pi*u);
            const float y=14.5F+4.2F*arch-2.3F*u+(v-.5F)*(7.1F-4.5F*u)+l.hairline;
            r=front(side*x,y);
            flow={side*(.52F+.61F*u),.75F-1.25F*u+jitter*.32F+l.sweep,.08F};
            length*=.7F+arch*.4F;
            width*=5.6F-2.1F*u;
            coverage=(.53F+.47F*arch)*smooth(0,.07F,u);
            curl={0,l.curl,0};
        } else if (lash) {
            const float x=eye_x-11.6F+u*23.9F;
            r=eyelid(side*x,lower);
            const float d=lower?-1.F:1.F;
            // Neighbouring lashes converge near the tips. Keep a small fan
            // between groups, especially at the outer canthus.
            const float clump=std::round(u*21.F)/21.F-u;
            flow={side*((u-.36F)*.98F+l.sweep+.18F*jitter),d*(.016F+v*.125F),1};
            curl={side*clump*18.F*l.clump,d*l.curl*(.81F+.45F*noise(k+11)),0};
            length*=.57F+.49F*std::sin(pi*.82F*u)+.09F*u;
            width*=lower?3.55F:4.62F;
        } else if (lip) {
            // The centre follows the philtrum. Outer hairs turn along the
            // corners instead of crossing the lip aperture.
            const float edge=smooth(.69F,1.F,u);
            const float height=std::clamp(l.sweep,0.F,1.F)*smooth(.18F,.96F,u);
            const float y=lip_y+11.55F+v*(9.1F-1.78F*u)-8.45F*u*u-2.39F*edge+
                2.45F*height+1.22F*jitter+l.hairline;
            r=front(side*(26.2F*u+.73F*jitter),y);
            coverage=(.61F+.39F*smooth(.01F,.19F,u))*(1-.59F*edge)*(1-.64F*v);
            flow={side*(.87F*std::sin(2.97F*u)+l.sweep*smooth(.0F,.37F,u)+.63F*jitter),-1,.16F};
            curl={side*.38F*l.curl,u*l.curl,0};
            length*=.59F+.085F*std::sin(pi*u)+.26F*v+.12F*u;
            width*=9.F;
        } else if (chin) {
            const float x=side*u*(9.F+19.4F*smooth(.02F,.61F,v)+2.9F*jitter);
            const float y=glm::mix(lip_y-15.F,chin_y+2.F,v)-u*u*4.2F;
            r=front(x,y+l.hairline);
            coverage=(.27F+.73F*smooth(.04F,.64F,v))*(1.F-.68F*smooth(.53F,1.F,u));
            flow={side*(jitter*.34F-u*.32F+.26F*(1-v))+l.sweep,-1,.30F-.12F*v};
            length*=(.54F+.42F*v)*(.99F-.35F*u*u);
            curl={side*l.curl*jitter,0,l.curl*(1.F-1.54F*v)};
            width*=17.F*(.37F+.63F*coverage);
        } else {
            // Cast towards the jaw from a fan of cheek directions. This keeps
            // roots on both side planes of the face, outside the lip aperture.
            const float angle=side*(sideburn?1.33F+u*.28F:1.54F*u);
            const float h=smooth(.12F,1.F,u);
            const float top=sideburn?12.F-18*(1-u):
                glm::mix(lip_y-19.F,-24.F,u*u)+7.8F*smooth(.102F,.01F,u)+
                19.2F*smooth(.107F,.235F,u)*(1-smooth(.24F,.59F,u))+3.6F*jitter;
            const float bottom=sideburn?lip_y-10.F+16*u:
                glm::mix(chin_y-4.F,lip_y-21.F,h)+13.F*smooth(.80F,1.F,u);
            const float y=glm::mix(top+l.hairline,bottom,v);
            const V dir{std::sin(angle),0,std::cos(angle)};
            const V center{0,y,-52};
            r=project(center+dir*150.F,-dir,133);
            if (r.point.z<-57 || (!sideburn && std::abs(r.point.x)<23 && y>lip_y-11)) continue;
            const float corner=smooth(.15F,.25F,u)*smooth(.45F,.26F,u);
            const float fullness=sideburn?(.41F+.59F*smooth(.01F,.57F,u))*(1-.16F*v):
                (.19F+.81F*smooth(.00F,.69F,v))*(1.F-.12F*h)+.16F*corner+.13F*smooth(.07F,.01F,u);
            coverage=fullness*(.9F+.2F*noise(k+71))*(sideburn?smooth(.0F,.27F,v):1.F);
            const float under=smooth(.54F,.99F,v);
            flow={side*(jitter*.51F-.11F-.32F*h*under+.21F*corner)+l.sweep,-1,
                  .51F*h-.52F*under-.17F*v};
            length*=(sideburn?.68F+.22F*v:(.39F+.47F*v+.18F*(1.F-h))*(1-.3F*smooth(.8F,1.F,u)))*
                     (.86F+.19F*noise(k+94));
            curl={side*l.curl,0,.25F*l.curl};
            width*=short_hair?9.F:sideburn?22.F:32.F;
        }
        if (r.weights==V(0) || !contains(l,r.point)) continue;
        Guide g;
        g.id=Id(i); g.root=r; g.variation=noise(k+5); g.width=width; g.weight=coverage;
        const V n=r.normal;
        if (!lash) {
            const auto tangent=unit(flow-n*glm::dot(flow,n),flow);
            flow=unit(glm::mix(tangent,unit(flow),brow?.04F:.45F)+n*(brow?.06F:short_hair?.60F:.18F));
        }
        // Equal sample counts within a region allow the whole layer to
        // expand from one indexed draw. The physical lengths still vary.
        const int segments=std::clamp(int(2+l.length*.2F),2,16);
        for (int j=0;j<=segments;++j) {
            const float t=float(j)/segments;
            const float rise=l.lift*std::sin(pi*t*.75F);
            auto p=r.point+unit(flow)*length*t+curl*(t*t)+n*(.09F+rise);
            if (!l.path.empty()) p=r.point+along(l.path,t)-l.path.front();
            g.points.push_back(p);
        }
        settle(std::move(g));
    }
}
} // namespace nane::hair
