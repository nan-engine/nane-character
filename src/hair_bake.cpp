#include "hair_bake.hpp"
#include "hair_solver.hpp"
#include "hair_splat.hpp"
#include "character_hair_motion.hpp"

#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace nane::hair {
namespace {
using Byte=std::uint8_t;
constexpr int columns=12;
constexpr float pad=.045F;
constexpr V up{0,1,0};

struct PatchPixel {
    float opacity{},weight{},light{},height{},flow{},id{};
};

struct Tile {
    int top{}, offset{}, height{};
};
struct Layout {
    std::array<Tile,20> tiles{};
    int cell{},height{};
    Layout(const Design& d,Id limit,bool woven) {
        // Facial patches occupy four columns apiece. Pack three layers
        // together and give them shorter charts than the scalp locks.
        cell=std::min(int(limit)/columns,d.quality==0?64:d.quality==1?96:160);
        int scalp=0,face=0;
        for (const auto& l:d.layers) if (l.enabled) {
            if (l.zone==Zone::scalp) ++scalp; else ++face;
        }
        const int faces=(face+2)/3;
        const int available=int(woven?limit/2:limit);
        const int half=std::min(cell*3/2,available/std::max(1,scalp*2+faces));
        if (cell<8 || half<8) throw std::runtime_error("Groom atlas budget is too small.");
        height=half*(scalp*2+faces);
        int head=0,slot=0;
        for (std::size_t i=0;i<d.layers.size();++i) if (d.layers[i].enabled) {
            if (d.layers[i].zone==Zone::scalp) {
                tiles[i]={head*half*2,0,half*2};
                ++head;
            } else {
                tiles[i]={(2*scalp+slot/3)*half,4*(slot%3)-3,half};
                ++slot;
            }
        }
    }
};

BakedPbrTextureSet atlas(const Design& d, const Layout& layout) {
    BakedPbrTextureSet t;
    t.slot_name="groom";
    t.target=CharacterPaintTarget::hair;
    if (!layout.height) return t;
    const int w=layout.cell;
    t.width=w*columns;
    t.height=layout.height;
    const auto bytes=std::size_t(t.width)*t.height*4;
    t.base_color_rgba.resize(bytes);
    t.normal_rgba.resize(bytes);
    t.metallic_roughness_rgba.resize(bytes);
    const auto byte=[](float x){return Byte(std::round(glm::clamp(x,0.F,1.F)*255.F));};
    std::vector<PatchPixel> pixels;
    for (std::size_t row=0;row<d.layers.size();++row) {
        const auto& l=d.layers[row];
        if (!l.enabled) continue;
        const auto tile=layout.tiles[row];
        const int h=tile.height;
        pixels.resize(std::size_t(w)*h);
        const bool face=l.zone!=Zone::scalp;
        const bool thin=l.zone==Zone::brows || l.zone==Zone::upper || l.zone==Zone::lower;
        const int cap=face?7:columns;
        for (int col=1;col<cap;++col) {
            if (face && col<3) continue;
            const bool tube=col==2, loose=col==7;
            std::fill(pixels.begin(),pixels.end(),PatchPixel{});
            const Id seed=hash(d.seed+col*223+Id(l.zone)*307U);
            const int n=tube?196:thin?4:face?9:loose?7:col>=8?55:79;
            const float diameter=std::clamp(l.thickness/75.F,.23F,2.65F)*float(w)/
                (tube?131.F:thin?4.6F:face?11.F:loose?13.F:85.F);
            const int steps=std::max(8,h/4);
            for (int strand=0;strand<n;++strand) {
                const auto k=hash(seed+Id(strand));
                const float u=(strand+noise(k))/float(n);
                const float reach=tube?1.10F:.72F+.31F*noise(k+1);
                const auto offset=2*pi*noise(k+4);
                const float height=.23F+.68F*noise(k+5);
                const float group=std::sin(3*pi*u+col);
                const float pigment=.66F+.86F*noise(k+7)+.19F*group;
                const float begin=tube?-.10F:face?-.04F:.13F*noise(k+2)-.045F;
                const auto position=[&](float v) {
                    const float radius=std::sin(pi*v);
                    const float curl=.06F*std::sin(6*v+col)+.034F*std::sin(13*v+offset);
                    const float shift=radius*(curl+group*.032F)+v*(noise(k+10)-.5F)*.114F;
                    const float x=tube?u+.042F*v+.008F*std::sin(19*v+offset):
                        .5F+(u-.5F)*(1-.33F*v*v)+shift;
                    return V((pad+(1-2*pad)*x)*w,(pad+(1-2*pad)*v)*h,height+.08F*std::sin(8*v+offset));
                };
                V a=position(begin);
                for (int y=1;y<=steps;++y) {
                    const float v=glm::mix(begin,reach,float(y)/steps);
                    const auto p=position(v);
                    const float opacity=tube?1.F:smooth(reach,reach-.16F,v)*smooth(begin,begin+.06F,v);
                    const float slope=(p.x-a.x)/std::max(.01F,p.y-a.y);
                    const float strength=(loose?1.45F:face?1.64F:2.2F)*opacity;
                    auto emit=[&](int i,float weight,float z) {
                        auto& px=pixels[i];
                        const float mass=weight*std::exp(z*3);
                        px.opacity+=weight;
                        px.weight+=mass;
                        px.light+=pigment*mass;
                        px.flow+=slope*mass;
                        px.height+=z*mass;
                        px.id+=noise(k+11)*mass;
                    };
                    splat(a,p,diameter,strength,w,h,emit);
                    if (tube && (u<.14F || u>.86F)) {
                        const auto wrap=V((u<.14F?1:-1)*w*(1-2*pad),0,0);
                        splat(a+wrap,p+wrap,diameter,strength,w,h,emit);
                    }
                    a=p;
                }
            }
            const auto sample=[&](int x,int y) {
                const auto& p=pixels[y*w+std::clamp(x,0,w-1)];
                return p.height/(.07F+p.weight);
            };
            for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
                const auto& p=pixels[y*w+x];
                const float u=glm::clamp(((x+.5F)/w-pad)/(1-2*pad),0.F,1.F);
                const float v=glm::clamp(((y+.5F)/h-pad)/(1-2*pad),0.F,1.F);
                const float shaft=p.weight>0?p.id/p.weight:.5F;
                const float depth=p.weight>0?p.height/p.weight:.46F;
                const float tilt=p.weight>0?p.flow/p.weight:0;
                const float volume=std::sin(pi*u);
                const float relief=sample(x-1,y)-sample(x+1,y);
                const float edge=smooth(0,.26F,volume);
                const float sheath=tube?.97F:.77F+.35F*volume;
                const float pigment=p.weight>.001F?p.light/p.weight:.87F;
                const auto rgb=glm::mix(l.color,l.tip,l.dye*smooth(.25F,1,v));
                const bool tie=col==1;
                const float shade=tie?.22F+.09F*std::cos(v*19):
                    (.55F+.45F*pigment)*sheath*(.74F+.31F*smooth(.0F,.38F,v))*
                    (1.F+.15F*std::sin(8.F*col)+.27F*(depth-.48F));
                // Spread a subpixel brow/lash across a wider raster footprint
                // and pay for the extra width with proportionally less opacity.
                const float weight=l.zone==Zone::brows?.47F:l.zone==Zone::lower?.69F:thin?.79F:
                    loose?.83F:face?.78F:1.F;
                const float alpha=tube||tie?1.F:(1-std::exp(-p.opacity))*edge*weight;
                const auto i=std::size_t((tile.top+y)*t.width+(tile.offset+col)*w+x)*4;
                for (int c=0;c<3;++c) t.base_color_rgba[i+c]=byte(rgb[c]*shade);
                t.base_color_rgba[i+3]=byte(alpha);
                t.normal_rgba[i]=byte(.5F+.031F*(shaft-.5F));
                t.normal_rgba[i+1]=byte(.5F+relief*.30F+(tube||tie?0.F:(u-.5F)*.32F));
                t.normal_rgba[i+2]=253;
                t.normal_rgba[i+3]=255;
                const float ao=tube?.78F+.19F*depth:
                    (.57F+.25F*volume+.18F*depth)*(.57F+.43F*smooth(0,.31F,v));
                t.metallic_roughness_rgba[i]=byte(ao);
                t.metallic_roughness_rgba[i+1]=byte((tie?.82F:face?.60F:.33F)+.17F*(shaft-.5F));
                t.metallic_roughness_rgba[i+2]=byte(glm::clamp(.5F+.34F*tilt,.09F,.91F));
                t.metallic_roughness_rgba[i+3]=byte(shaft);
            }
        }
    }
    return t;
}
CookedSkinVertex bind(const Root& root,const CharacterMeshBuildResult& mesh) {
    std::array<std::pair<float,std::uint16_t>,12> scores{};
    int n=0;
    for (int k=0;k<3;++k) {
        const auto& s=mesh.skin_vertices.at(root.vertices[k]);
        for (int j=0;j<4;++j) {
            const float w=s.weights[j]*root.weights[k];
            if (w<=0) continue;
            int slot=0;
            while (slot<n && scores[slot].second!=s.joints[j]) ++slot;
            if (slot==n) scores[n++].second=s.joints[j];
            scores[slot].first+=w;
        }
    }
    std::ranges::sort(scores,std::greater{});
    CookedSkinVertex dst;
    for (int i=0;i<4;++i) {
        dst.joints[i]=scores[i].second;
        dst.weights[i]=scores[i].first;
    }
    sanitize_skin_vertex(dst,Id(mesh.skeleton.bones.size()));
    return dst;
}

class Builder {
public:
    const Design& d;
    const Simulation& s;
    const CharacterMeshBuildResult& m;
    Layout layout;
    Bake result;
    std::array<int,3> motion{};
    int chest=-1;
    Id layer{};
    Root root;
    CookedSkinVertex skin;
    bool face=false;
    struct Moving {
        Guide guide;
        V orientation{};
    };
    std::vector<Moving> moving;
    std::vector<WeaveChart> charts;
    void vertex(V p,V n,V tangent,float u,float v,int col,float motion_gain=0) {
        if (result.vertices.size()>=320000) throw std::runtime_error("Groom exceeds vertex budget.");
        // The hanging part rolls over the collar when the head turns.
        // Blend the rest pose continuously across the same anatomical band
        // on every lobe, tassel, driver and follower, including static LODs.
        const float support=face || chest<0?0.F:smooth(60.F,178.F,-p.y)*
            glm::mix(.945F,.71F,smooth(s.center.z-28.F,s.center.z+67.F,p.z));
        p=s.model(p);
        const auto tile=layout.tiles[layer];
        const float x=(tile.offset+col+pad+u*(1-2*pad))/columns;
        const float y=1-(tile.top+(pad+v*(1-2*pad))*tile.height)/layout.height;
        result.vertices.push_back({{p.x,p.y,p.z},{n.x,n.y,n.z},{x,y},
                                   {tangent.x,tangent.y,tangent.z,1}});
        auto weight=skin;
        const auto blend=[&](int bone,float amount) {
            if (bone<0 || amount<=0) return;
            const auto joint=std::uint16_t(bone);
            const auto match=std::ranges::find(weight.joints,joint);
            auto slot=std::size_t(match-weight.joints.begin());
            if (match==weight.joints.end()) {
                slot=std::size_t(std::ranges::min_element(weight.weights)-weight.weights.begin());
                weight.weights[slot]=0;
                sanitize_skin_vertex(weight,Id(m.skeleton.bones.size()));
                weight.joints[slot]=joint;
            }
            for (auto& w:weight.weights) w*=1-amount;
            weight.weights[slot]+=amount;
        };
        if (!face && motion_gain>0 && motion[0]>=0) {
            const int slot=root.point.z<s.center.z-30?2:root.point.x>0?0:1;
            blend(motion[slot],motion_gain);
        }
        blend(chest,support);
        result.skin.push_back(weight);
        if (face) result.face.push_back(root);
    }
    void connect(Id first,Id stride) {
        for (Id i=first;i<first+stride-1;++i) {
            result.indices.insert(result.indices.end(),{i,i+1,i+stride,i+stride,i+1,i+stride+1});
        }
    }
    void ribbon(const Guide& g,std::span<const V> p,float width,int col,V hint={},float lift=0) {
        V old_side{};
        const auto& l=d.layers[layer];
        for (std::size_t j=0;j<p.size();++j) {
            const float t=float(j)/float(p.size()-1);
            const V tangent=unit(p[std::min(j+1,p.size()-1)]-p[j?j-1:0]);
            V n=face?root.normal:unit((p[j]-s.center)/(s.radii*s.radii));
            if (l.zone==Zone::upper || l.zone==Zone::lower) {
                // Tilt the ribbon around the shaft so some lashes keep
                // their silhouette when the camera moves into profile.
                n=unit(V((g.variation-.5F)*1.48F,1,0));
            }
            if (hint!=V(0)) n=hint;
            auto side=unit(glm::cross(n,tangent),j?old_side:V(1,0,0));
            if (j && glm::dot(side,old_side)<0) side=-side;
            if (j) side=unit(glm::mix(side,old_side,.25F));
            old_side=side;
            if (face) n=unit(glm::cross(tangent,side),n);
            else n=unit(n-tangent*glm::dot(n,tangent)*.18F,n);
            const float root_taper=face?1.F:glm::mix(.32F,1.F,smooth(0,.24F,t));
            const float taper=1-(face?.91F:.81F)*smooth(face?.2F:g.taper,1,t);
            const float radius=width*root_taper*taper*.5F;
            const float wiggle=lift*std::sin(pi*t);
            const Id first=Id(result.vertices.size());
            for (int i=0;i<2;++i) {
                const float sign=i?1.F:-1.F;
                V pos=p[j]+side*(sign*radius)+n*wiggle;
                const auto normal=unit(n+side*(g.lean+sign*(face?.048F:.128F)));
                vertex(pos,normal,tangent,float(i),t,col,t*t*g.weight*.52F);
            }
            if (j) connect(first-2,2);
        }
    }
    void tube(std::span<const V> points,std::span<const float> radii,int sides,int col,
              Id seed=0,float flatten=1.F,Id group=0) {
        V axis{1,0,0};
        if (seed) charts.push_back({Id(result.vertices.size()),layer,group,seed,sides+1,
            {points.begin(),points.end()},{radii.begin(),radii.end()}});
        std::vector<V> frames;
        frames.reserve(points.size());
        for (std::size_t i=0;i<points.size();++i) {
            const float t=float(i)/float(points.size()-1);
            const auto tangent=unit(points[std::min(i+1,points.size()-1)]-points[i?i-1:0]);
            axis=unit(axis-glm::dot(axis,tangent)*tangent,unit(glm::cross(up,tangent),{0,0,1}));
            frames.push_back(axis);
            const V across=glm::cross(tangent,axis);
            const Id first=Id(result.vertices.size());
            for (int j=0;j<=sides;++j) {
                const float u=float(j)/sides;
                const float a=2*pi*(u+noise(seed))+t*(seed?.42F:0.F);
                const V n=unit(axis*std::cos(a)+across*(std::sin(a)/flatten));
                const V r=axis*std::cos(a)+across*(std::sin(a)*flatten);
                vertex(points[i]+radii[i]*r,n,tangent,u,t,col);
            }
            if (i) connect(first-Id(sides+1),Id(sides+1));
        }
        if (!seed || d.surface_only || d.layers[layer].texture_only) return;
        // Short, overlapping flyaways leave the braid, change winding a
        // little, then return to it. Their normals follow the flattened lobe.
        const auto& l=d.layers[layer];
        const int count=std::min(86,int(points.size()*(.05F+3.1F*l.flyaways)));
        for (int j=0;j<count;++j) {
            const auto k=hash(seed+j);
            const int last=int(points.size())-1;
            const int from=int(noise(k)*std::max(1,last-8));
            const int until=std::min(last,from+9+int(noise(k+1)*19));
            for (int i=from;i<=until;++i) {
                const float f=float(i-from)/(until-from);
                const float a=2*pi*noise(k+2)+f*(noise(k+3)-.5F)*.96F;
                const V tangent=unit(points[std::min(i+1,last)]-points[std::max(i-1,0)]);
                const V across=glm::cross(tangent,frames[i]);
                const V normal=unit(frames[i]*std::cos(a)+across*(std::sin(a)/flatten));
                const V side=unit(glm::cross(normal,tangent));
                const V r=frames[i]*std::cos(a)+across*(flatten*std::sin(a));
                const V center=points[i]+r*radii[i]+normal*((.59F+2.13F*noise(k+4))*std::sin(f*pi)-.19F);
                const Id first=Id(result.vertices.size());
                const float w=.13F+.91F*std::sin(f*pi);
                vertex(center-side*w,normal,tangent,0,f,7);
                vertex(center+side*w,normal,tangent,1,f,7);
                if (i>from) connect(first-2,2);
            }
        }
    }
    void bundle(const Guide& g) {
        const auto& l=d.layers[layer];
        auto p=g.points;
        const float rad=g.width;
        const bool braid=g.type==Guide::Type::weave;
        const bool knot=g.type==Guide::Type::knot;
        const auto bundle_start=Id(result.vertices.size());
        std::array<TressFxStrands::Band,3> surfaces{};
        const auto band=[&](V at,V dir,float r) {
            std::array<V,5> points{at-dir*3.3F,at-dir*2.7F,at,at+dir*2.7F,at+dir*3.3F};
            std::array<float,5> sizes{r*.86F,r,r*.96F,r,r*.86F};
            tube(points,sizes,14,1);
        };
        if (braid || knot) {
            if (braid && !g.attached_points) {
                const V tangent=unit(p[1]-p[0]);
                const V normal=unit(p[0]-root.point);
                const std::array<V,4> collar{p[0]-normal*(rad*.73F),p[0]-normal*(rad*.35F),
                    p[0],p[0]+tangent*(rad*.65F)};
                const std::array<float,4> sizes{rad*1.16F,rad*1.02F,rad*.86F,rad*.59F};
                tube(collar,sizes,16,2);
                band(p[0],unit(tangent+normal),rad*.93F);
            }
            float length=0;
            std::vector<float> distance;
            for (std::size_t i=0;i<p.size();++i) {
                if (i) length+=glm::distance(p[i-1],p[i]);
                distance.push_back(length);
            }
            const auto count=std::clamp(int(length/l.pitch*(30+6*d.quality)),26,340);
            const float end=braid?std::clamp(1.F-40.F/std::max(1.F,length),.69F,.94F):1.F;
            const auto sample=[&](float t) {
                const float s0=length*t;
                const auto j=std::clamp(std::size_t(std::lower_bound(distance.begin(),distance.end(),s0)-distance.begin()),std::size_t(1),p.size()-1);
                return glm::mix(p[j-1],p[j],(s0-distance[j-1])/std::max(.001F,distance[j]-distance[j-1]));
            };
            // Share local spacing between lobes. Independent phase drift
            // would pull two members through one another at a crossing.
            const float weave_seed=2*pi*noise(hash(g.id+d.seed));
            const float hand=(g.lane%2)?-1.F:1.F;
            const float attached=g.attached_points?distance[g.attached_points-1]/std::max(.01F,length):0;
            for (int strand=0;strand<(braid?3:1);++strand) {
                std::vector<V> path;
                std::vector<float> widths;
                V x={1,0,0};
                for (int j=0;j<=count;++j) {
                    const float t=end*j/count;
                    const V c=.5F*sample(t)+.25F*(sample(std::min(1.F,t+.012F))+sample(std::max(0.F,t-.012F)));
                    const V dir=unit(sample(std::min(1.F,t+.009F))-sample(std::max(0.F,t-.009F)));
                    x=unit(x-dir*glm::dot(x,dir),unit(glm::cross(dir,up),{0,0,1}));
                    const V y=glm::cross(dir,x);
                    const float phase=length*t/l.pitch;
                    const float neck=smooth(attached*.85F,end,t);
                    const float tension=.16F*std::sin(3.6F*phase+weave_seed)+.056F*std::sin(phase*9.8F);
                    const float phi=2*pi*(phase+strand/3.F+.057F*g.lane+.23F*neck)+tension;
                    const float growth=glm::mix(g.attached_points?.21F:.70F,1.F,smooth(0,.09F+.46F*attached,t));
                    const float cinch=smooth(end-.061F,end,t);
                    const float r=rad*(1-(g.attached_points?.395F:.31F)*neck)*growth*(1-.27F*cinch);
                    const float amp=r*(1-.76F*cinch);
                    const float twist=hand*(.26F*std::sin(2.6F*phase+weave_seed)+.36F*neck);
                    const V over=x*std::cos(twist)+y*std::sin(twist);
                    const V under=y*std::cos(twist)-x*std::sin(twist);
                    const float spread=.81F-.073F*std::cos(2.F*phi);
                    const float shoulder=std::sin(2.F*phi)*(.49F+.053F*std::sin(phi+weave_seed));
                    path.push_back(braid?c+amp*(over*(hand*spread*std::sin(phi))+under*shoulder):c);
                    const float slack=.070F*std::sin(5.1F*phase+strand*2.12F+weave_seed);
                    widths.push_back(r*(braid?.678F+.042F*std::cos(2*phi)+slack:.69F));
                }
                const int sides=12+d.quality*2;
                surfaces[strand]={Id(result.vertices.size())-bundle_start,Id(path.size()),Id(sides+1)};
                tube(path,widths,sides,2,hash(g.id+strand+d.seed)|1U,braid?.84F:1.F,g.id);
            }
            if (knot) return;
            band(sample(end),unit(sample(end+.019F)-sample(end-.019F)),rad*(g.attached_points?.52F:.58F));
            std::vector<V> tail;
            for (int i=0;i<=16;++i) tail.push_back(sample(glm::mix(end-.007F,1.F,i/16.F)));
            p=std::move(tail);
        } else {
            const V tangent=unit(p[1]-p[0]);
            const V normal=unit(p[0]-root.point);
            const V axis=unit(normal+tangent,normal);
            const V cinch=p[0]+axis*(rad*.37F);
            const std::array<V,5> collar{p[0]-normal*(rad*.8F),p[0]-normal*(rad*.49F),
                p[0],cinch,p[0]+tangent*(rad*.78F)};
            const std::array<float,5> radii{rad*1.24F,rad*1.14F,rad,rad*.88F,rad*.76F};
            tube(collar,radii,16,2);
            band(cinch,axis,rad*1.14F);
        }
        if (d.surface_only || l.texture_only) {
            std::vector<float> sizes;
            for (std::size_t i=0;i<p.size();++i) {
                const float t=float(i)/float(p.size()-1);
                sizes.push_back(rad*(braid?.42F:.94F)*(.91F+.34F*std::sin(pi*t))*(1-.93F*smooth(.58F,1,t)));
            }
            tube(p,sizes,12,2);
            return;
        }
        const int n=braid?68:59+18*d.quality;
        for (int k=0;k<n;++k) {
            const float a=2*pi*float(k)*.61803399F;
            const float spread=std::sqrt(noise(k+273));
            const float extent=noise(k+178);
            std::vector<V> path;
            const int steps=braid?5:std::clamp(int(p.size()),6,32);
            const float begin=0;
            V x{1,0,0};
            for (int j=0;j<=steps;++j) {
                const float t=float(j)/steps;
                const float u=begin+t*(1-begin)*(.78F+extent*.22F);
                const V tangent=unit(along(p,u+.01F)-along(p,u-.01F));
                x=unit(x-tangent*glm::dot(x,tangent));
                const V y=glm::cross(tangent,x);
                const float phase=a+t*(.62F*std::sin(4*a)+.27F*std::cos(7*a));
                const float r=rad*spread*(braid?.31F+.36F*t+.25F*std::sin(pi*t):.76F+.94F*std::sin(pi*t)+.28F*t);
                path.push_back(along(p,u)+r*(x*std::cos(phase)+y*std::sin(phase)));
            }
            Guide strand;
            strand.taper=.47F; strand.weight=0;
            const auto width=rad*(braid?.37F:.75F)*l.width;
            const V orientation{std::cos(a),.02F,std::sin(a)};
            if (d.tressfx && !braid) {
                strand.root=root;
                strand.layer=layer;
                strand.id=g.id+Id(k)+1;
                strand.width=width;
                strand.variation=noise(strand.id);
                strand.points=std::move(path);
                moving.push_back({std::move(strand),orientation});
            } else ribbon(strand,path,width,3+k%4,orientation);
        }
        if (d.tressfx && braid) {
            // One core strip drives all three plait lobes, the band and
            // tassel together. The portion woven into the scalp stays put.
            Guide core=g;
            if (core.attached_points>1)
                core.points.erase(core.points.begin(),core.points.begin()+core.attached_points-1);
            if (core.points.size()<2 || glm::distance(core.points.front(),core.points.back())<12) return;
            if (result.bindings.size()>=24) throw std::runtime_error("Too many dynamic plaits.");
            core.width=rad*.36F;
            core.taper=.81F;
            core.variation=noise(g.id+d.seed);
            result.bindings.push_back({bundle_start,Id(result.vertices.size())-bundle_start,Id(moving.size()),surfaces});
            moving.push_back({std::move(core),unit(V(root.normal.x,0,root.normal.z),{0,0,-1})});
        }
    }
    void moving_strips() {
        if (moving.empty()) return;
        if (moving.size()>8192 || d.followers<0 || d.followers>4)
            throw std::runtime_error("TressFX guide budget exceeded.");
        result.moving_first=Id(result.vertices.size());
        result.moving_count=Id(moving.size());
        Id suggested=8;
        for (const auto& record:moving) {
            const auto& l=d.layers.at(record.guide.layer);
            if (l.length>270) {suggested=32; break;}
            if (l.length>170 || (l.form==Form::loose && l.length>125)) suggested=16;
        }
        // All guides in a dispatch share the same resolution. Keep the low-end
        // fallback renderable even if history cannot be reserved in the game.
        Id count=d.tressfx_points?Id(d.tressfx_points):suggested;
        const auto vertices=[&] { return result.moving_first+2ULL*count*moving.size()*(1U+d.followers); };
        while (!d.tressfx_points && count>8 && vertices()>320000) count/=2;
        if ((count!=8 && count!=16 && count!=32) || vertices()>320000)
            throw std::runtime_error("TressFX strip budget exceeded. Reduce points, followers or density.");
        result.moving_points=count;
        for (auto& record:moving) {
            auto& g=record.guide;
            layer=g.layer;
            root=g.root;
            skin=bind(root,m);
            const auto& l=d.layers[layer];
            result.moving_stiffness+=l.stiffness;
            result.moving_gravity+=l.gravity;
            result.fiber_radius+=l.thickness*.0000005F;
            std::array<V,32> locations;
            auto centers=std::span(locations).first(count);
            for (Id j=0;j<count;++j) centers[j]=along(g.points,float(j)/(count-1U));
            // No spring-bone displacement on the same strip. The GPU
            // reads the skinned centres and carries each follower with it.
            g.weight=0;
            ribbon(g,centers,g.width,((g.id%2)?3:8)+int(g.variation*4),record.orientation);
            const auto seed=hash(g.id+layer*113U+d.seed);
            for (int i=0;i<d.followers;++i) {
                std::array<V,32> samples;
                auto strand=std::span(samples).first(count);
                const float phase=noise(seed+3U*i)*2*pi;
                const float sign=i%2==0?1.F:-1.F;
                for (Id j=0;j<count;++j) {
                    const float t=float(j)/(count-1U);
                    const auto normal=record.orientation==V(0)?unit((centers[j]-s.center)/(s.radii*s.radii)):
                        record.orientation;
                    const auto tangent=unit(centers[std::min(count-1,j+1)]-centers[j?j-1:0]);
                    const auto side=unit(glm::cross(normal,tangent),{1,0,0});
                    const float radius=g.width*(.19F+.24F*t+.11F*std::sin(t*pi+phase));
                    strand[j]=centers[j]+side*sign*radius+
                        normal*((.26F+1.52F*noise(seed+3U*i+1))*std::sin(pi*t));
                }
                ribbon(g,strand,std::clamp(g.width*.15F,.32F,1.25F),7,record.orientation);
            }
        }
        result.moving_stiffness/=result.moving_count;
        result.moving_gravity/=result.moving_count;
        result.fiber_radius/=result.moving_count;
        if (d.fibers) {
            TressFxStrands detail{};
            detail.bindings=result.bindings;
            detail.particles=count;
            detail.guides=result.moving_count;
            detail.followers=Id(d.followers);
            detail.fibers=Id(d.fibers);
            result.children_per_guide=detail.fiber_count();
            result.runtime_fibers+=detail.fiber_strips()*result.children_per_guide;
        }
    }
    void generate() {
        for (int i=0;i<3;++i) motion[i]=m.skeleton.find_bone_index(character_hair_bones[i]);
        if (d.collisions) {
            chest=m.skeleton.find_bone_index("Chest");
            if (chest<0) chest=m.skeleton.find_bone_index("Spine_03");
        }
        Id last_face=UINT32_MAX;
        const auto attach=[&](const Guide& g) {
            const auto& l=d.layers[layer];
            if (!d.tressfx || !l.attached_fibers || !face) return;
            if (last_face!=layer) {
                last_face=layer;
                result.attached.push_back({Id(result.vertices.size()),0,Id(g.points.size()),
                    Id(l.attached_fibers),l.thickness*.0000005F});
            }
            auto& group=result.attached.back();
            if (group.particles!=g.points.size() || group.end()!=result.vertices.size())
                throw std::runtime_error("Facial hair group is not contiguous.");
            ++group.guides;
        };
        // Prefix first so NMR1 pays only for the expressive part of the groom.
        for (int pass=0;pass<2;++pass) {
            face=pass==0;
            for (const auto& g:s.guides) {
                const auto& l=d.layers[g.layer];
                if ((l.zone!=Zone::scalp)!=face) continue;
                layer=g.layer; root=g.root; skin=bind(root,m);
                if (g.type!=Guide::Type::lock) { bundle(g); continue; }
                if (d.surface_only || l.texture_only || !g.cards || (!face && l.undercut && g.weight<.35F)) continue;
                if (l.zone>=Zone::moustache) {
                    const float fullness=glm::clamp(g.weight,0.F,1.F);
                    const auto long_hair=smooth(9.F,25.F,l.length);
                    // The surface handles close stubble. Use more free geometry
                    // at the jaw and on longer locks that separate from skin.
                    if (l.length<2.2F || noise(g.id+g.layer*173U)>glm::mix(.17F+.76F*fullness,1.F,long_hair))
                        continue;
                    const float width=g.width*glm::mix(.24F+.37F*fullness,1.F,long_hair);
                    attach(g);
                    ribbon(g,g.points,width,3+int(g.variation*4),{},.27F*fullness);
                    continue;
                }
                if (d.tressfx && !face && g.weight>.52F && l.form!=Form::crop &&
                    l.form!=Form::braid && l.form!=Form::bun && l.form!=Form::ponytail &&
                    glm::length(g.points.back()-g.points.front())>24.F) {
                    moving.push_back({g});
                    continue;
                }
                const float footprint=l.zone==Zone::brows?2.62F:face?1.58F:1.F;
                attach(g);
                ribbon(g,g.points,g.width*footprint,(!face && g.id%2?8:3)+int(g.variation*4));
                if (!face && g.variation<l.flyaways*1.4F)
                    ribbon(g,g.points,std::min(.9F,g.width*.10F),7,{},1.4F+3*noise(g.id+331));
            }
        }
        Id available=TressFxStrands::attached_pair_budget;
        for (auto& group:result.attached) {
            const Id pairs=group.guides*group.particles;
            group.fibers=std::min(group.fibers,available/pairs);
            available-=group.fibers*pairs;
            result.attached_fibers+=group.fibers*group.guides;
        }
        std::erase_if(result.attached,[](const auto& group){return !group.fibers;});
        result.runtime_fibers=result.attached_fibers;
    }
};
} // namespace

CookedSkinVertex bind_root(const Root& root,const CharacterMeshBuildResult& mesh) {
    return bind(root,mesh);
}

Bake bake(const Design& d,const Simulation& sim,const CharacterMeshBuildResult& mesh,Id limit) {
    if (d.layers.size()>20 || d.quality<0 || d.quality>2)
        throw std::runtime_error("Invalid groom atlas settings.");
    const auto size=std::min(2048U,limit);
    const bool woven=std::ranges::any_of(sim.guides,[](const auto& g) {
        return g.type==Guide::Type::weave || g.type==Guide::Type::knot;});
    Builder b{d,sim,mesh,Layout(d,size,woven)};
    b.generate();
    b.moving_strips();
    if (!b.result.indices.empty()) {
        b.result.maps=atlas(d,b.layout);
        if (!b.charts.empty()) weave_maps(b.result,d,sim,b.charts,size);
    }
    b.result.root_first=Id(b.result.indices.size());
    if (!sim.base_indices.empty()) bake_scalp(b.result,d,sim,mesh,limit);
    if (d.facial_beard()) bake_beard(b.result,d,sim,mesh,limit);
    if (d.collisions && b.result.moving_count) b.result.colliders=sim.colliders;
    return std::move(b.result);
}

BakeStats stats(const Bake& b,const Design& d,const Simulation& s) {
    // Three BC7 images per atlas and BC4 displacement for the surface.
    // Count actual 4x4 blocks in all mip tails, excluding container headers.
    const auto storage=[](Id w,Id h,Id bytes) {
        std::uint64_t size=0;
        while (w && h) {
            size+=std::uint64_t((w+3)/4)*((h+3)/4)*bytes;
            if (w==1 && h==1) break;
            w=std::max(1U,w/2); h=std::max(1U,h/2);
        }
        return size;
    };
    return {Id(s.guides.size()),s.particles,s.contacts,b.fibers,Id(b.vertices.size()),
            Id(b.indices.size()/3),Id((b.indices.size()-b.root_first)/3),Id(b.face.size()),
            b.moving_count,b.moving_count?Id(d.followers):0U,b.moving_points,
            b.runtime_fibers,b.attached_fibers,Id(b.colliders.size()),
            b.maps.width,b.maps.height,b.scalp.width,b.scalp.height,
            storage(b.maps.width,b.maps.height,48)+storage(b.scalp.width,b.scalp.height,56),s.max_stretch};
}

void resize_morphs(std::vector<Byte>& bytes,Id prefix,std::span<const Root> bindings) {
    if (bytes.size()<16 || std::memcmp(bytes.data(),"NMR1",4)!=0)
        throw std::runtime_error("No facial morph header.");
    std::array<Id,4> header{};
    std::memcpy(header.data(),bytes.data(),16);
    const Id old=header[1], count=header[2];
    if (!prefix || prefix>old || !count || count>1024 || old>10000000 ||
        bytes.size()!=16+12ULL*old*count || bindings.size()>320000)
        throw std::runtime_error("Invalid groom morph dimensions.");
    header[1]=prefix+Id(bindings.size());
    const auto size=16+12ULL*count*header[1];
    if (size>(96ULL<<20)) throw std::runtime_error("Facial groom exceeds the NMR1 budget. Reduce face density.");
    std::vector<Byte> out(size);
    std::memcpy(out.data(),header.data(),16);
    for (Id target=0;target<count;++target) {
        const Byte* src=bytes.data()+16+12ULL*target*old;
        Byte* dst=out.data()+16+12ULL*target*header[1];
        std::memcpy(dst,src,std::size_t(prefix)*12);
        dst+=std::size_t(prefix)*12;
        for (const auto& root:bindings) {
            for (int j=0;j<6;++j) {
                float value=0;
                for (int k=0;k<3;++k) {
                    const Id v=root.vertices[k];
                    if (v>=prefix) throw std::runtime_error("Hair root outside facial morph prefix.");
                    std::uint16_t bits;
                    std::memcpy(&bits,src+12ULL*v+std::size_t(j)*2,2);
                    value+=root.weights[k]*glm::unpackHalf1x16(bits);
                }
                const auto packed=glm::packHalf1x16(value);
                std::memcpy(dst,&packed,2);
                dst+=2;
            }
        }
    }
    bytes.swap(out);
}

void insert(CharacterMeshBuildResult& m,const Bake& b,std::vector<Byte>& bytes) {
    if (b.indices.empty()) return;
    Id base=Id(m.vertices.size());
    if (!bytes.empty()) {
        if (bytes.size()<16) throw std::runtime_error("No morph header.");
        std::memcpy(&base,bytes.data()+4,4);
        if (base>m.vertices.size()) throw std::runtime_error("Bad morph prefix.");
        resize_morphs(bytes,base,b.face);
    }
    if (m.vertices.size()+b.vertices.size()>UINT32_MAX || m.indices.size()+b.indices.size()>UINT32_MAX ||
        m.skin_vertices.size()!=m.vertices.size()) throw std::runtime_error("Groom mesh overflow.");
    m.vertices.insert(m.vertices.begin()+base,b.vertices.begin(),b.vertices.end());
    m.skin_vertices.insert(m.skin_vertices.begin()+base,b.skin.begin(),b.skin.end());
    if (!m.vertex_paint_targets.empty()) {
        if (base>m.vertex_paint_targets.size()) throw std::runtime_error("Bad groom paint targets.");
        m.vertex_paint_targets.insert(m.vertex_paint_targets.begin()+base,b.vertices.size(),Byte(CharacterPaintTarget::hair));
    }
    const auto pad_attribute=[&](auto& attribute,auto value) {
        if (attribute.empty()) return;
        if (attribute.size()!=m.vertices.size()-b.vertices.size()) throw std::runtime_error("Groom attribute size mismatch.");
        attribute.insert(attribute.begin()+base,b.vertices.size(),value);
    };
    pad_attribute(m.vertex_garment_zones,Byte(0));
    pad_attribute(m.vertex_garment_ao,1.F);
    pad_attribute(m.vertex_garment_curv,.5F);
    for (auto& i:m.indices) if (i>=base) i+=Id(b.vertices.size());
    PbrMaterial mat{};
    mat.model=MaterialModel::strand_hair;
    mat.ior=1.55F;
    if (b.root_first) m.submeshes.push_back({"groom",CharacterPaintTarget::hair,Id(m.indices.size()),
        b.root_first,Id(m.submeshes.size()),mat});
    if (b.indices.size()>b.root_first) m.submeshes.push_back({"groom_roots",CharacterPaintTarget::hair,
        Id(m.indices.size())+b.root_first,Id(b.indices.size())-b.root_first,Id(m.submeshes.size())});
    for (auto i:b.indices) m.indices.push_back(base+i);
    for (const auto& v:b.vertices) {
        V p(v.position[0],v.position[1],v.position[2]);
        m.bounds_min=glm::min(m.bounds_min,p);
        m.bounds_max=glm::max(m.bounds_max,p);
    }
}
} // namespace nane::hair
