#include "hair_bake.hpp"
#include "hair_solver.hpp"
#include "hair_splat.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace nane::hair {
namespace {
using V2=glm::vec2;
using Byte=std::uint8_t;

// A second continuous chart covers both cheeks, lip, chin and the turn
// under the mandible. The source head UV seam can be anywhere in the beard.
V2 chart(V p) {
    const float r=glm::length(V2(p.x,p.z+52));
    const float lower=smooth(-66,-118,p.y);
    return {.5F+std::atan2(p.x,p.z+52.F)/3.72F,
            (21-p.y+lower*(84-r)*.64F)/210.F};
}
struct Pixel {
    V sum{};
    float optical{},weight{},height{};
};
struct Density {
    float lift{},weight{};
};
struct Beard {
    int w,h;
    std::vector<Pixel> pixels;
    std::vector<Density> density;
    explicit Beard(int n):w(n),h(n/2),pixels(std::size_t(w)*h),density(std::size_t(w/8)*(h/8)) {}
    int cell(int x,int y) const {
        return std::clamp(y,0,h/8-1)*(w/8)+std::clamp(x,0,w/8-1);
    }
    int index(int x,int y) const {
        return std::clamp(y,0,h-1)*w+std::clamp(x,0,w-1);
    }
    void segment(V a,V b,V color,float diameter,float strength) {
        splat(a,b,diameter,strength,w,h,[&](int i,float amount,float z) {
            auto& v=pixels[i];
            v.optical+=amount;
            // The upper shafts contribute more to the reflection; all
            // layers occlude the skin. Accumulation is order independent.
            const float mass=amount*(.22F+z*z*3.F);
            v.sum+=color*mass;
            v.height+=mass*z;
            v.weight+=mass;
        });
    }
    void volume(V2 location,float dist,float lift,float weight) {
        const V2 pos=location/8.F;
        const float reach=std::max(1.2F,dist*float(w)/(290.F*8.F));
        const int radius=int(std::ceil(reach));
        for (int y=std::max(0,int(pos.y)-radius);y<=std::min(h/8-1,int(pos.y)+radius);++y)
            for (int x=std::max(0,int(pos.x)-radius);x<=std::min(w/8-1,int(pos.x)+radius);++x) {
                const auto delta=V2(x+.5F,y+.5F)-pos;
                const float k=weight*smooth(1,0,glm::dot(delta,delta)/(reach*reach));
                auto& v=density[cell(x,y)];
                v.weight+=k;
                v.lift+=lift*k;
            }
    }
    float depth(V2 uv) const {
        const auto c=uv*V2(w/8,h/8)-.5F;
        const int x=int(std::floor(c.x)),y=int(std::floor(c.y));
        const auto f=glm::fract(c);
        float sum=0;
        for (int j=0;j<2;++j) for (int i=0;i<2;++i) {
            const auto& v=density[cell(x+i,y+j)];
            sum+=(i?f.x:1-f.x)*(j?f.y:1-f.y)*v.lift/(.52F+v.weight);
        }
        return sum;
    }
};

void rasterize(Bake& b,const Design& d,const Simulation& s,Beard& image) {
    const V2 size(image.w,image.h);
    const float pixels=float(image.w)/300.F;
    for (const auto& g:s.guides) {
        const auto& l=d.layers[g.layer];
        if (l.zone<Zone::moustache || g.width<=0) continue;
        const bool lip=l.zone==Zone::moustache,chin=l.zone==Zone::chin,short_hair=l.length<3;
        const auto root=chart(g.root.point)*size;
        const auto mid=chart(along(g.points,.62F))*size;
        const float length=std::min(glm::length(mid-root)/pixels/.62F,lip?9.F:14.F);
        const auto delta=mid-root;
        const auto dir=glm::length(delta)>.01F?glm::normalize(delta):V2(0,1);
        const V2 side(dir.y,-dir.x);
        const float lift=std::min(lip?1.6F:chin?2.45F:4.F,.35F+length*(lip?.19F:.39F))*
                         (l.zone==Zone::sideburns?smooth(10.F,-24.F,g.root.point.y):1.F);
        const float weight=glm::clamp(g.weight,0.F,1.F);
        const float spread=lip?1.4F:short_hair?3.4F:2.9F;
        // A short clipped beard exposes the distribution of individual
        // roots. Avoid a dark tuft at each guide by spreading a finer fan
        // across its footprint, preserving the local direction and tint.
        const float clipped=(lip || chin) ? 0.F :
            smooth(2.25F,3.F,l.length)*smooth(10.5F,7.7F,l.length)*smooth(1.4F,1.F,l.density);
        const auto seed=hash(d.seed+g.layer*2251+g.id);
        image.volume(root+dir*length*pixels*.57F,lip?4.1F:7.6F,lift,weight);
        // Each simulated guide seeds a fan of finer hairs. Stagger growth,
        // bend and taper, preserving guide edits in both colour and relief.
        const float per_guide=(lip?5.5F:chin?7.F:short_hair?11.F:12.F)*(.16F+weight*1.02F);
        const int count=int(per_guide*(1.F+.58F*clipped)+noise(seed+90));
        const float angle=noise(seed+72)*2.F*pi;
        for (int j=0;j<count;++j) {
            const auto k=hash(seed+Id(j));
            auto jitter=V2(noise(k+1)+noise(k+2)-1,noise(k+3)+noise(k+5)-1);
            if (clipped>0) {
                const float a=angle+float(j)*2.39996323F;
                const float r=std::sqrt((float(j)+noise(k+6))/float(count));
                jitter=glm::mix(jitter, V2(std::cos(a),std::sin(a))*r*1.33F+.20F*jitter, clipped);
            }
            const auto from=root+jitter*pixels*spread;
            const float extent=pixels*length*(.72F+.42F*noise(k+10));
            const float arc=(noise(k+8)-.5F)*(lip?.32F:.58F);
            const float tone=.60F+.93F*noise(k+9);
            const float depth=.25F+.72F*noise(k+7);
            const float strength=(.62F+.81F*weight)*(short_hair?1.24F:lip?1.75F:2.25F)*(1-.27F*clipped);
            const float diameter=glm::clamp(l.thickness*.001F*l.width,.025F,.35F)*pixels*
                                 (1.68F+.67F*noise(k+12))*(1-.22F*clipped);
            const int n=std::max(2,int(extent*.49F));
            V previous(from,.16F);
            for (int i=1;i<=n;++i) {
                const float u=float(i)/n;
                const auto at=from+(dir+side*(arc*u+.16F*jitter.x))*extent*u;
                const V color=glm::mix(l.color,l.tip,l.dye*u)*tone*(.82F+.33F*u);
                const V next(at,depth*(.38F+.57F*std::sin(2.54F*u)));
                image.segment(previous,next,color,diameter,strength*(1-.78F*smooth(.48F,1,u)));
                previous=next;
            }
            ++b.fibers;
        }
    }
}

void append_maps(Bake& b,const Beard& image) {
    auto& map=b.scalp;
    map.slot_name="groom_roots";
    map.target=CharacterPaintTarget::hair;
    map.width=Id(image.w);
    const auto start=std::size_t(map.height)*map.width;
    map.height+=Id(image.h);
    const auto bytes=std::size_t(map.width)*map.height*4;
    map.base_color_rgba.resize(bytes);
    map.normal_rgba.resize(bytes);
    map.metallic_roughness_rgba.resize(bytes);
    b.height.resize(bytes);
    const auto byte=[](float v){return Byte(std::round(glm::clamp(v,0.F,1.F)*255));};
    b.beard_mask.resize(image.pixels.size());
    // A single coarse texel can cross the alpha cutoff several times along
    // a thin shaft. Use the surrounding optical coverage to transfer sparse
    // hairs to the underlying skin, keeping the relief for denser patches.
    const int step=std::clamp(image.w/192,3,12);
    const int cols=(image.w+step-1)/step,rows=(image.h+step-1)/step;
    const auto cell=[&](int x,int y){return std::clamp(y,0,rows-1)*cols+std::clamp(x,0,cols-1);};
    std::vector<float> veil(std::size_t(cols)*rows);
    for (int y=0;y<image.h;++y) for (int x=0;x<image.w;++x) {
        const auto index=image.index(x,y);
        const auto amount=1-std::exp(-image.pixels[index].optical*.57F);
        b.beard_mask[index]=byte(amount);
        veil[cell(x/step,y/step)]+=amount/(step*step);
    }
    const auto density=[&](int x,int y) {
        const auto p=V2(x+.5F,y+.5F)/float(step)-.5F;
        const auto col=int(std::floor(p.x)), row=int(std::floor(p.y));
        const auto f=glm::fract(p);
        return glm::mix(glm::mix(veil[cell(col,row)],veil[cell(col+1,row)],f.x),
                        glm::mix(veil[cell(col,row+1)],veil[cell(col+1,row+1)],f.x),f.y);
    };
    const auto z=[&](int x,int y){
        const auto& p=image.pixels[image.index(x,y)];
        return p.height/(p.weight+.18F);
    };
    for (int y=0;y<image.h;++y) for (int x=0;x<image.w;++x) {
        const auto index=image.index(x,y);
        const auto& p=image.pixels[index];
        const auto i=(start+index)*4;
        const V n=unit({(z(x-1,y)-z(x+1,y))*.54F,(z(x,y-1)-z(x,y+1))*.54F,1});
        const V color=p.weight>.001F?p.sum/p.weight:V(.20F,.15F,.12F);
        const float height=z(x,y);
        const float amount=b.beard_mask[index]/255.F;
        const float fullness=smooth(.105F,.64F,density(x,y));
        for (int j=0;j<3;++j) {
            map.base_color_rgba[i+j]=byte(color[j]);
            map.normal_rgba[i+j]=byte(.5F+.5F*n[j]);
            b.height[i+j]=byte(.50F+(.42F*height-.153F)*fullness);
        }
        map.base_color_rgba[i+3]=byte(smooth(.10F,.78F,amount)*(.24F+.76F*fullness));
        map.normal_rgba[i+3]=b.height[i+3]=255;
        map.metallic_roughness_rgba[i]=byte(.87F+.13F*height);
        map.metallic_roughness_rgba[i+1]=byte(.75F-.08F*height);
        map.metallic_roughness_rgba[i+3]=255;
        if (b.strand_lighting) {
            map.metallic_roughness_rgba[i+2]=byte(.5F+.14F*n.y);
            map.metallic_roughness_rgba[i+3]=byte(height);
        }
    }
}
} // namespace

glm::vec2 beard_uv(V p) { return chart(p); }

void bake_beard(Bake& b,const Design& d,const Simulation& s,const CharacterMeshBuildResult& m,Id limit) {
    if (std::ranges::none_of(s.guides,[&](const auto& g){return d.layers[g.layer].zone>=Zone::moustache;}))
        return;
    auto skin=std::ranges::find(m.submeshes,"gnm_skin",&CharacterSubmeshBuild::name);
    if (skin==m.submeshes.end()) skin=std::ranges::find(m.submeshes,"skin",&CharacterSubmeshBuild::name);
    if (skin==m.submeshes.end()) throw std::runtime_error("Missing beard skin.");
    const Id w=b.scalp.width?b.scalp.width:std::min(limit,512U<<d.quality);
    if (w<128 || w>2048) throw std::runtime_error("Invalid beard texture size.");
    const Beard image=[&] {
        Beard result{int(w)};
        rasterize(b,d,s,result);
        return result;
    }();
    // Duplicate only the skin triangles inside the support of the strokes.
    // Each new vertex inherits the exact bone weights and face morphs of its
    // source. A shared SPOM texture keeps the beard and scalp in one draw.
    std::vector<Id> lookup(m.vertices.size(),UINT32_MAX);
    std::vector<CookedModelVertex> verts;
    std::vector<CookedSkinVertex> weights;
    std::vector<Id> triangles;
    std::vector<Root> roots;
    const auto old_height=b.scalp.height;
    const auto stack=float(old_height+image.h);
    const auto position=[&](Id i) {
        const auto& v=m.vertices.at(i);
        return (V(v.position[0],v.position[1],v.position[2])-s.origin)/s.mm;
    };
    const auto end=std::size_t{skin->first_index}+skin->index_count;
    if (end>m.indices.size() || skin->index_count%3U)
        throw std::runtime_error("Invalid beard skin triangle range.");
    for (std::size_t i=skin->first_index;i<end;i+=3) {
        const std::array ids{m.indices.at(i),m.indices.at(i+1),m.indices.at(i+2)};
        const V c=(position(ids[0])+position(ids[1])+position(ids[2]))/3.F;
        if (c.y>18 || c.y<-156 || c.z<-69 || glm::length(V2(c.x,c.z+52))<32.F) continue;
        if (image.depth(chart(c))<.005F && std::ranges::none_of(ids,[&](Id v){
            return image.depth(chart(position(v)))>.005F;})) continue;
        for (const auto id:ids) {
            auto& dst=lookup[id];
            if (dst==UINT32_MAX) {
                const auto& v=m.vertices[id];
                const auto p=position(id);
                auto uv=glm::clamp(chart(p),.002F,.998F);
                const auto n=unit({v.normal[0],v.normal[1],v.normal[2]});
                const auto dir=b.strand_lighting?V(.08F,-1,.12F):unit(V(p.z+52,0,-p.x),{1,0,0});
                const auto t=unit(dir-n*glm::dot(n,dir),dir);
                const auto out=s.model(p+n*(.24F+image.depth(uv)));
                dst=Id(verts.size());
                const auto vcoord=1-(float(old_height)+uv.y*image.h)/stack;
                verts.push_back({{out.x,out.y,out.z},{n.x,n.y,n.z},{uv.x,vcoord},{t.x,t.y,t.z,1}});
                roots.push_back({{id,id,id},{1,0,0},p,n});
                weights.push_back(m.skin_vertices.at(id));
            }
            triangles.push_back(dst);
        }
    }
    if (verts.empty()) return;
    if (verts.size()+b.vertices.size()>360000) throw std::runtime_error("Beard mesh budget exceeded.");
    const auto prefix=Id(b.face.size());
    if (b.moving_count) b.moving_first+=Id(verts.size());
    for (auto& binding:b.bindings) binding.first_vertex+=Id(verts.size());
    if (old_height && b.root_first<b.indices.size()) {
        const auto scalp=*std::min_element(b.indices.begin()+b.root_first,b.indices.end());
        for (auto i=scalp;i<b.vertices.size();++i) {
            auto& v=b.vertices[i].texcoord[1];
            v=1-(1-v)*old_height/stack;
        }
    }
    for (auto& i:b.indices) if (i>=prefix) i+=Id(verts.size());
    for (auto id:triangles) b.indices.push_back(prefix+id);
    b.vertices.insert(b.vertices.begin()+prefix,verts.begin(),verts.end());
    b.skin.insert(b.skin.begin()+prefix,weights.begin(),weights.end());
    b.face.insert(b.face.end(),roots.begin(),roots.end());
    b.relief_m=d.relief*s.mm;
    append_maps(b,image);
}
} // namespace nane::hair
