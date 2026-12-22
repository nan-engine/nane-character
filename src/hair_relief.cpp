#include "hair_bake.hpp"
#include "hair_solver.hpp"
#include "hair_splat.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace nane::hair {
namespace {
using V2=glm::vec2;
constexpr int grid=128;
struct Field {
    V2 flow{};
    float weight{},volume{},coverage{};
    float mass{},crest{},tone{};
    float lateral{},shaved{};
    int layer=-1;
};
struct Texel { float light{}, height{}; };

V2 norm(V2 v) {
    const auto len=glm::length(v);
    return len<1.e-6F?V2(0,1):v/len;
}
V2 project(V p,const Simulation& s) {
    const V v=unit((p-s.center)/s.radii);
    const float polar=std::acos(std::clamp(v.y,-1.F,1.F));
    return V2(.5F)+norm({v.x,v.z})*(polar*.188F);
}
int index(int x,int y,int n) {return std::clamp(y,0,n-1)*n+std::clamp(x,0,n-1);}
int cell(V2 uv) { return index(int(uv.x*grid),int(uv.y*grid),grid); }
float cross(V2 a,V2 b) {return a.x*b.y-a.y*b.x;}

// Project the solved flow and lift into a disk with no seam at the nape.
// A root-to-tip vector is accumulated separately from the outer envelope.
std::vector<Field> comb(const Design& d,const Simulation& s) {
    std::vector<Field> field(std::size_t(grid)*grid);
    for (const auto& g:s.guides) {
        if (g.type!=Guide::Type::lock || d.layers[g.layer].zone!=Zone::scalp) continue;
        V2 prev=project(g.points[0],s);
        const auto& layer=d.layers[g.layer];
        const bool textured=layer.form!=Form::crop && g.cards;
        const auto radius=[&](V p){return (glm::length((p-s.center)/s.radii)-1)*92.F;};
        for (std::size_t i=1;i<g.points.size();++i) {
            const auto uv=project(g.points[i],s);
            const V2 delta=uv-prev;
            const V2 mid=(uv+prev)*(.5F*grid);
            prev=uv;
            if (glm::length(delta)>.21F) continue;
            const float h=(glm::length(((g.points[i-1]+g.points[i])*.5F-s.center)/s.radii)-1)*92.F;
            if (textured && std::abs(h)<66 && glm::length(delta)>.0001F) {
                // Project the curved locks as anisotropic splats. The upper
                // envelope grows into the gap below the free silhouette.
                const V a((uv-delta)*float(grid),radius(g.points[i-1]));
                const V b(uv*float(grid),radius(g.points[i]));
                splat(a,b,std::max(1.28F,g.width*.39F),1.F,grid,grid,[&](int j,float amount,float z) {
                    auto& f=field[j];
                    const float weight=amount*std::exp(glm::clamp(.23F*z,-6.F,7.F));
                    f.crest+=weight*z;
                    f.mass+=weight;
                    f.tone+=weight*(g.variation-.5F);
                });
            }
            const float amount=i==1?1.8F:.48F;
            for (int y=std::max(0,int(mid.y)-5);y<=std::min(grid-1,int(mid.y)+5);++y)
                for (int x=std::max(0,int(mid.x)-5);x<=std::min(grid-1,int(mid.x)+5);++x) {
                    const auto diff=V2(x+.5F,y+.5F)-mid;
                    const float w=amount*std::max(0.F,1-glm::dot(diff,diff)/32.F);
                    auto& f=field[y*grid+x];
                    f.flow+=norm(delta)*w;
                    f.weight+=w;
                    f.volume+=h*w;
                }
        }
    }
    for (std::size_t k=0;k<s.base_indices.size();k+=3) {
        const auto& a=s.base[s.base_indices[k]];
        const auto& b=s.base[s.base_indices[k+1]];
        const auto& c=s.base[s.base_indices[k+2]];
        const auto lo=glm::min(a.uv,glm::min(b.uv,c.uv))*float(grid);
        const auto hi=glm::max(a.uv,glm::max(b.uv,c.uv))*float(grid);
        const float det=cross(b.uv-a.uv,c.uv-a.uv);
        if (std::abs(det)<1.e-10F) continue;
        for (int y=int(lo.y);y<=int(hi.y);++y) for (int x=int(lo.x);x<=int(hi.x);++x) {
            const V2 diff=V2(x+.5F,y+.5F)/float(grid)-a.uv;
            const float u=cross(diff,c.uv-a.uv)/det,v=cross(b.uv-a.uv,diff)/det;
            if (std::min({u,v,1-u-v})<-.001F) continue;
            auto& f=field[index(x,y,grid)];
            if (f.layer>=0) continue;
            f.layer=int(a.layer);
            f.coverage=a.coverage*(1-u-v)+b.coverage*u+c.coverage*v;
            const auto skin=a.root.point*(1-u-v)+b.root.point*u+c.root.point*v;
            f.lateral=skin.x;
            if (d.layers[f.layer].undercut) {
                const float z=unit((skin-s.center)/s.radii).z;
                f.shaved=smooth(47.F,31.F,skin.y-8.F*z);
            }
            const float radius=(glm::length((skin-s.center)/s.radii)-1)*92.F;
            if (f.weight>0) f.volume=glm::clamp(f.volume/f.weight-radius,0.F,40.F);
            if (f.mass>.0001F) {
                const auto top=glm::clamp(f.crest/f.mass-radius,0.F,50.F);
                f.volume=glm::mix(f.volume,std::max(f.volume,top),.91F*smooth(0,.19F,f.mass));
                f.tone/=f.mass;
            }
        }
    }
    for (int y=0;y<grid;++y) for (int x=0;x<grid;++x) {
        auto& f=field[y*grid+x];
        if (f.layer<0) continue;
        const auto& l=d.layers[f.layer];
        const V2 uv=V2(x+.5F,y+.5F)/float(grid);
        const V2 crown=uv-V2(.533F+.065F*l.part,.398F);
        const auto radial=norm(crown);
        const auto swirl=V2(-radial.y,radial.x)*l.whorl;
        const float strength=smooth(.21F,0,glm::length(crown));
        V2 main=norm(f.flow);
        if (l.form==Form::crop || f.shaved>.5F)
            main=norm(glm::mix(radial,main,.59F*smooth(0.F,4.F,f.weight)));
        f.flow=norm(glm::mix(main,norm(radial*(.94F-.88F*strength)+swirl),strength*std::abs(l.whorl)));
        if (l.form==Form::crop) f.coverage*=.985F-.17F*smooth(.030F,.001F,glm::length(crown));
    }
    // A smooth inner envelope fills space between clumps. Filter the solved
    // distance to actual skin, leaving the direction field and rim intact.
    for (int pass=0;pass<3;++pass) {
        const auto prev=field;
        for (int y=1;y<grid-1;++y) for (int x=1;x<grid-1;++x) {
            const int i=y*grid+x;
            if (prev[i].layer<0) continue;
            float sum=0,w=0;
            for (int k:{0,1,-1,grid,-grid}) {
                const auto& f=prev[i+k];
                if (f.layer==prev[i].layer && f.weight>0) {sum+=f.volume; ++w;}
            }
            if (w>0) {field[i].volume=sum/w;field[i].weight=1;}
        }
    }
    // Extend the field into the gutters, including the exact perimeter vertices.
    for (int pass=0;pass<3;++pass) {
        auto prev=field;
        for (int y=0;y<grid;++y) for (int x=0;x<grid;++x) {
            auto& f=field[y*grid+x];
            if (f.layer>=0) continue;
            for (auto k:{-1,1,-grid,grid}) {
                const auto j=y*grid+x+k;
                if (j>=0 && j<grid*grid && prev[j].layer>=0) {
                    f=prev[j]; f.coverage=0;
                    break;
                }
            }
        }
    }
    return field;
}

Field sample(const std::vector<Field>& field,V2 uv) {
    const auto xy=uv*float(grid)-.5F;
    const int x=int(std::floor(xy.x)),y=int(std::floor(xy.y));
    const auto f=glm::fract(xy);
    Field result;
    result.layer=field[cell(uv)].layer;
    for (int j=0;j<2;++j) for (int i=0;i<2;++i) {
        const auto& p=field[index(x+i,y+j,grid)];
        const float w=(i?f.x:1-f.x)*(j?f.y:1-f.y);
        result.flow+=p.flow*w;
        result.coverage+=p.coverage*w;
        result.volume+=p.volume*w;
        result.tone+=p.tone*w;
        result.lateral+=p.lateral*w;
        result.shaved+=p.shaved*w;
    }
    return result;
}
void stamp(std::vector<Texel>& a,int n,V2 p,float brightness,float depth,float alpha) {
    const int x=int(p.x),y=int(p.y);
    if (x<0 || y<0 || x>=n-1 || y>=n-1) return;
    const auto f=glm::fract(p);
    for (int j=0;j<2;++j) for (int i=0;i<2;++i) {
        auto& px=a[(y+j)*n+x+i];
        const float weight=std::min(1.F,alpha*(i?f.x:1-f.x)*(j?f.y:1-f.y));
        px.light=glm::mix(px.light,brightness,weight);
        px.height=glm::mix(px.height,depth,weight);
    }
}
void fibers(Bake& b,const Design& d,const std::vector<Field>& field,int n,std::vector<Texel>& a) {
    const float scale=float(n)/486.F;
    // These children exist only during the bake. Integrated coverage preserves
    // subpixel shafts in the pigment, height and normal maps.
    for (Id i=0;i<(n>1024?514000U:355000U);++i) {
        const auto k=hash(i+d.seed);
        const V2 root{noise(k+33),noise(k+91)};
        const auto f=sample(field,root);
        if (f.layer<0) continue;
        const auto& l=d.layers[f.layer];
        if (noise(k+45)>std::min(.99F,l.density*.76F)) continue;
        const bool shaved=f.shaved>.5F;
        const bool crop=l.form==Form::crop || shaved;
        const V2 forward=norm(f.flow);
        const V2 side(-forward.y,forward.x);
        const float bend=(noise(k+1)-.5F)*(.26F+.69F*(1-l.clump));
        const float length=std::clamp(l.length*.88F,1.3F,shaved?1.9F:crop?8.F:16.F)*(.71F+.77F*noise(k+7));
        const float h=.26F+.62F*noise(k+4);
        const float light=.32F+1.19F*noise(k+5)+.26F*h;
        const float opacity=std::clamp(l.thickness*.013F,.28F,1.75F);
        const int steps=std::max(2,int(length*scale*1.32F));
        V2 p=root*float(n);
        V2 tangent=forward;
        for (int step=0;step<steps;++step) {
            const float u=float(step)/steps;
            if (step%5==0) tangent=norm(sample(field,p/float(n)).flow);
            const float taper=.95F-.65F*smooth(.62F,1.F,u);
            stamp(a,n,p,light*(.72F+.28F*u),h,opacity*taper);
            p+=(tangent+side*(bend*(.42F+u)+.06F*std::sin(5*u)))*(length*scale/steps);
        }
        ++b.fibers;
    }
}
} // namespace

void bake_scalp(Bake& b,const Design& d,const Simulation& s,const CharacterMeshBuildResult& m,Id limit) {
    const auto field=comb(d,s);
    b.strand_lighting=std::ranges::any_of(s.base,[&](const BaseVertex& v) {
        const auto& l=d.layers[v.layer];
        // Match the short stubble of an undercut to the cropped scalp.
        // The long upper section still uses the anisotropic lock atlas.
        return l.form!=Form::crop && !l.undercut;
    });
    const auto start=Id(b.vertices.size());
    if (start+s.base.size()>360000) throw std::runtime_error("Scalp vertex budget exceeded.");
    for (const auto& v:s.base) {
        const auto& l=d.layers[v.layer];
        const auto f=sample(field,v.uv);
        const auto radial=unit((v.root.point-s.center)/(s.radii*s.radii));
        const auto n=unit(glm::mix(radial,v.root.normal,.45F));
        const auto side=norm(v.uv-.5F);
        const float a=glm::length(v.uv-.5F)/.188F;
        const V da(side.x*std::cos(a),-std::sin(a),side.y*std::cos(a));
        const V db(side.y,0,-side.x);
        const auto flow=b.strand_lighting?norm(f.flow):V2(1,0);
        const V tu=(da*glm::dot(side,flow)+db*(side.y*flow.x-side.x*flow.y))*s.radii;
        const V t=unit(tu-n*glm::dot(n,tu),{1,0,0});
        const bool swept=l.form==Form::swept || l.form==Form::part;
        const float fade=swept?smooth(.22F,.85F,v.coverage):smooth(.44F,.98F,v.coverage);
        const float crop=std::clamp(l.length*.44F,.55F,4.F);
        const float side_lift=smooth(-36.F,66.F,v.root.point.y);
        const float limit_mm=std::max(2.F,l.lift)*(.3F+.92F*side_lift)+1.3F;
        const float envelope=std::clamp(f.volume*((d.surface_only || l.texture_only)?1.12F:swept?.73F:.88F),1.2F,limit_mm);
        const float lift=l.form==Form::crop?crop:glm::mix(1.15F,envelope,smooth(1,swept?17.F:22.F,v.depth));
        // Let the swept lengths cross the nape and temple without a
        // second, raised contour where the skin carrier ends.
        const float low=swept?1.F-smooth(-22.F,35.F,v.root.point.y):0.F;
        const float under=glm::mix(lift,std::min(lift,1.95F),low);
        const float volume=.23F+glm::mix(under,1.28F,f.shaved)*fade;
        const V p=s.model(v.root.point+n*volume);
        b.vertices.push_back({{p.x,p.y,p.z},{n.x,n.y,n.z},{v.uv.x,1-v.uv.y},{t.x,t.y,t.z,-1}});
        b.skin.push_back(bind_root(v.root,m));
    }
    for (auto i:s.base_indices) b.indices.push_back(start+i);
    auto& map=b.scalp;
    map.slot_name="groom_roots";
    map.target=CharacterPaintTarget::hair;
    const int n=int(std::min(limit,d.quality==0?512U:d.quality==1?1024U:2048U));
    if (n<128) throw std::runtime_error("Scalp texture budget below 128.");
    map.width=map.height=n;
    const auto size=std::size_t(n)*n;
    std::vector<Texel> pixels(size);
    for (Id i=0;i<size;++i) pixels[i]={.67F+.18F*noise(i),.16F+.13F*noise(i+23)};
    fibers(b,d,field,n,pixels);
    b.relief_m=d.relief*s.mm;
    map.base_color_rgba.resize(4*size);
    map.normal_rgba.resize(4*size);
    map.metallic_roughness_rgba.resize(4*size);
    b.height.resize(4*size);
    b.coverage.resize(size);
    const auto byte=[](float x){return std::uint8_t(std::round(glm::clamp(x,0.F,1.F)*255.F));};
    const auto height=[&](int x,int y){return pixels[index(x,y,n)].height;};
    for (int y=0;y<n;++y) for (int x=0;x<n;++x) {
        const auto i=std::size_t(y)*n+x;
        const auto f=sample(field,V2(x+.5F,y+.5F)/float(n));
        const auto& l=d.layers[f.layer<0?0:f.layer];
        const auto texel=pixels[i];
        const float grain=noise(Id(i))-.5F;
        const float shaved=f.shaved;
        float cover=f.coverage;
        if (l.woven && l.lanes>1 && cover>.06F) {
            // Evaluate the part at texture resolution. A mesh-edge fade
            // alone draws a straight skin strip as wide as a scalp cell.
            const float s_coord=float(y)/n;
            const float offset=.46F*std::sin(s_coord*51.F)+.32F*std::sin(s_coord*193.F)+
                               .17F*std::sin(s_coord*337.F);
            const float spacing=128.F/l.lanes;
            const float x0=f.lateral-l.part*46.F-offset;
            const float column=glm::clamp(std::round(x0/spacing+l.lanes*.5F),1.F,float(l.lanes-1));
            const float dist=std::abs(x0-(column-l.lanes*.5F)*spacing);
            const float split=smooth(.08F,1.95F,dist+.42F*grain+.41F*(texel.height-.51F));
            cover*=.34F+.66F*split;
        }
        // Short stubble has fewer overlapping shafts. Lower its pigment
        // concentration without turning the entire region into cutout noise.
        const float dense=glm::clamp(cover+(texel.light-.87F)*.14F+grain*.0854F,0.F,1.F);
        const float stubble=glm::clamp(.47F+.22F*smooth(.51F,1.1F,dense)
            -.24F*(texel.height-.57F)+.25F*grain,.13F,.97F);
        b.coverage[i]=byte(dense*glm::mix(1.F,stubble,shaved));
        const float ao=.63F+.34F*texel.height;
        const auto rgb=l.color*glm::clamp(1.F+(texel.light-.90F)*(1.43F+.61F*shaved),.29F,2.24F);
        const auto color=rgb*(1.31F-.31F*dense)*glm::clamp(1.F+.46F*f.tone,.78F,1.22F);
        // A pixel can disappear independently of the carrier. Vary coverage
        // along the same child fibers as the height field, including at fades.
        const float alpha=smooth(.34F,.99F,dense+(texel.height-.49F)*.80F);
        const V normal=unit({(height(x-1,y)-height(x+1,y))*.73F,(height(x,y-1)-height(x,y+1))*.73F,1});
        for (int j=0;j<3;++j) {
            map.base_color_rgba[4*i+j]=byte(color[j]);
            map.normal_rgba[4*i+j]=byte(.5F+.5F*normal[j]);
            b.height[4*i+j]=byte(.16F+texel.height*.75F);
        }
        map.metallic_roughness_rgba[4*i]=byte(ao);
        map.metallic_roughness_rgba[4*i+1]=byte(.80F-.11F*texel.height);
        map.metallic_roughness_rgba[4*i+2]=0;
        map.base_color_rgba[4*i+3]=byte(alpha);
        map.normal_rgba[4*i+3]=map.metallic_roughness_rgba[4*i+3]=b.height[4*i+3]=255;
        if (b.strand_lighting) {
            map.normal_rgba[4*i]=byte(.5F+.072F*normal.x);
            map.normal_rgba[4*i+1]=byte(.5F+.36F*normal.y);
            map.metallic_roughness_rgba[4*i]=byte(ao*(.86F+.12F*texel.height));
            map.metallic_roughness_rgba[4*i+1]=byte(.47F+.14F*texel.height+.23F*shaved);
            map.metallic_roughness_rgba[4*i+2]=byte(.5F+.08F*normal.x);
            map.metallic_roughness_rgba[4*i+3]=byte(texel.height);
        }
    }
}
} // namespace nane::hair
