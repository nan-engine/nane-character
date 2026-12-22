#include "hair_bake.hpp"
#include "hair_solver.hpp"
#include "hair_splat.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace nane::hair {
namespace {
// Bake proximity at the tube vertices. At a crossover a neighbouring
// lock can cover the receiving hemisphere even before the two touch.
// The guide samples share the same arc-length parameter across a plait.
std::vector<float> exposure(const Bake& b,const Simulation& sim,const WeaveChart& chart,
                            std::span<const WeaveChart> all) {
    const int rings=int(chart.centers.size());
    std::vector<float> out(std::size_t(rings)*chart.stride,1.F);
    for (int i=0;i<rings;++i) for (int q=0;q<chart.stride;++q) {
        const int j=i*chart.stride+q;
        const auto& v=b.vertices[chart.first+j];
        const V p=(V(v.position[0],v.position[1],v.position[2])-sim.origin)/sim.mm;
        const V n(v.normal[0],v.normal[1],v.normal[2]);
        float cover=0;
        for (const auto& other:all) {
            if (&other==&chart || other.layer!=chart.layer || other.group!=chart.group) continue;
            float weight=0;
            for (int k=std::max(0,i-9);k<=std::min(int(other.centers.size())-1,i+9);++k) {
                const auto delta=other.centers[k]-p;
                const auto d=std::max(.001F,glm::length(delta));
                const float r=other.radii[k];
                const float facing=smooth(-.48F,.68F,glm::dot(n,delta)/d);
                const float attenuation=1-smooth(.90F,2.48F,d/std::max(.1F,r));
                weight=std::max(weight,(.24F+.76F*facing)*attenuation);
            }
            cover+=weight;
        }
        out[j]=std::max(.24F,std::exp(-1.22F*cover));
    }
    return out;
}

struct Fiber {
    float mass{},light{},id{},slope{},z{};
};

// Unwrap the actual lobes, with a periodic gutter at each seam. Several
// scales of curl share a guide while individual shafts have varying height
// and reflectance. These transient splats never become draw primitives.
void paint(Bake& b,const Layer& layer,const WeaveChart& chart,const std::vector<float>& ao,
           int x0,int y0,int w,int h) {
    const int pad=std::max(2,std::min(8,std::min(w,h)/8));
    const float across=float(w-2*pad),along=float(h-2*pad);
    const int sides=chart.stride-1, last=int(chart.centers.size())-1;
    auto& maps=b.maps;
    for (int i=0;i<=last;++i) for (int j=0;j<=sides;++j) {
        auto& v=b.vertices[chart.first+i*chart.stride+j];
        v.texcoord={(x0+pad+across*j/sides)/maps.width,1-(y0+pad+along*i/last)/maps.height};
    }
    const auto byte=[](float x){return std::uint8_t(std::round(std::clamp(x,0.F,1.F)*255.F));};
    std::vector<Fiber> pixels(std::size_t(w)*h);
    const int n=std::max(46,int(across*.88F));
    const float diameter=std::clamp(layer.thickness/75.F,.46F,1.86F)*1.08F;
    const float phase=2*pi*noise(chart.seed);
    const int steps=std::max(10,h/4);
    for (int strand=0;strand<n;++strand) {
        const auto k=hash(chart.seed+strand);
        const float u=(strand+noise(k))/n;
        const auto id=noise(k+1);
        const float group=std::sin(2*pi*7*u+phase);
        const float z=.12F+.80F*noise(k+5);
        const float light=.36F+1.57F*id*id+.24F*group;
        const float offset=2*pi*noise(k+2);
        const auto point=[&](float v) {
            const float curve=.029F*std::sin(32*v+phase)+.017F*std::sin(43*v+5*u);
            const float drift=.008F*group*std::sin(19*v+group)+.006F*std::sin(39*v+offset);
            return V(pad+(u+curve+drift)*across,pad+along*v,z+.19F*std::sin(27*v+offset));
        };
        auto a=point(-.10F);
        for (int j=1;j<=steps;++j) {
            const auto p=point(-.10F+1.20F*j/steps);
            const float slope=(p.x-a.x)/std::max(.01F,p.y-a.y);
            const auto deposit=[&](int i,float strength,float height) {
                auto& pixel=pixels[i];
                const float weight=strength*std::exp(height*3.F);
                pixel.mass+=weight;
                pixel.light+=weight*light;
                pixel.slope+=weight*slope;
                pixel.id+=weight*id;
                pixel.z+=weight*height;
            };
            splat(a,p,diameter,1.F,w,h,deposit);
            if (a.x<2*pad+7 || a.x>w-2*pad-7) {
                const V wrap(a.x<.5F*w?across:-across,0,0);
                splat(a+wrap,p+wrap,diameter,1.F,w,h,deposit);
            }
            a=p;
        }
    }
    b.fibers+=n;
    const auto height=[&](int x,int y) {
        const auto& p=pixels[y*w+std::clamp(x,0,w-1)];
        return p.z/(.21F+p.mass);
    };
    for (int y=0;y<h;++y) {
        const float v=std::clamp((y+.5F-pad)/along,0.F,1.F);
        const int row=std::min(last-1,int(v*last));
        const float f=v*last-row;
        const V color=glm::mix(layer.color,layer.tip,layer.dye*smooth(.25F,1,v));
        for (int x=0;x<w;++x) {
            const float u=(x+.5F-pad)/across;
            const float q=(u-std::floor(u))*sides;
            const int col=std::min(sides-1,int(q));
            const auto sample=[&](int i) {
                const int j=i*chart.stride+col;
                return glm::mix(ao[j],ao[j+1],q-col);
            };
            const float openness=glm::mix(sample(row),sample(row+1),f);
            const auto& p=pixels[y*w+x];
            const float inv=1/std::max(.0001F,p.mass);
            const float shaft=p.id*inv;
            const float tilt=p.slope*inv;
            const auto z=height(x,y);
            const float ridge=height(x-1,y)-height(x+1,y);
            const float shade=(.67F+.58F*openness)*(.39F+.66F*p.light*inv+.31F*z);
            const auto index=4ULL*((y0+y)*maps.width+x0+x);
            for (int c=0;c<3;++c) maps.base_color_rgba[index+c]=byte(color[c]*shade);
            maps.base_color_rgba[index+3]=255;
            maps.normal_rgba[index]=byte(.5F+.085F*(shaft-.5F));
            maps.normal_rgba[index+1]=byte(.5F+.43F*ridge);
            maps.normal_rgba[index+2]=248;
            maps.normal_rgba[index+3]=255;
            maps.metallic_roughness_rgba[index]=byte((.13F+.87F*openness)*(.79F+.27F*z));
            maps.metallic_roughness_rgba[index+1]=byte(.46F+.24F*(.5F-shaft));
            maps.metallic_roughness_rgba[index+2]=byte(.5F-.40F*tilt+.13F*(shaft-.5F));
            maps.metallic_roughness_rgba[index+3]=byte(shaft);
        }
    }
}
} // namespace

void weave_maps(Bake& b,const Design& d,const Simulation& sim,std::span<const WeaveChart> charts,Id limit) {
    auto& maps=b.maps;
    const int count=int(charts.size());
    const int columns=std::min(count,std::max(6,int(std::ceil(std::sqrt(3.F*count)))));
    const int rows=(count+columns-1)/columns;
    const int w=std::min(384,int(maps.width)/columns);
    const int h=std::min(d.quality==0?464:d.quality==1?960:1408,int(limit-maps.height)/rows);
    if (w<16 || h<16) throw std::runtime_error("Too many woven sections for the selected atlas size.");
    const auto origin=maps.height;
    maps.height+=h*rows;
    const auto size=4ULL*maps.width*maps.height;
    maps.base_color_rgba.resize(size);
    maps.normal_rgba.resize(size);
    maps.metallic_roughness_rgba.resize(size);
    for (auto& v:b.vertices) v.texcoord[1]=1-(1-v.texcoord[1])*float(origin)/maps.height;
    for (int i=0;i<count;++i) {
        const auto& chart=charts[i];
        paint(b,d.layers[chart.layer],chart,exposure(b,sim,chart,charts),
              (i%columns)*w,origin+(i/columns)*h,w,h);
    }
}
} // namespace nane::hair
