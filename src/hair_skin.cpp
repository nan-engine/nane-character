#include "hair_bake.hpp"
#include "hair_solver.hpp"
#include "skin_texels.hpp"
#include "cooked_texture_asset.hpp"
#include "png_encoder.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace nane::hair {
namespace {
using U8=std::uint8_t;
V color(std::span<const U8> pixels,std::size_t i) {
    return V(pixels[i],pixels[i+1],pixels[i+2])/255.F;
}

bool raised_roots(const Design& d,const Bake& b) {
    return !b.coverage.empty() && !d.surface_only &&
        std::ranges::any_of(d.layers,[](const Layer& l) {
            return l.enabled && l.zone==Zone::scalp && l.form!=Form::crop && !l.texture_only;
        });
}

// Opposing locks mask the narrow grazing reflection from a parting.
// A one-sided sample would also dull exposed skin in front of the hairline.
float shelter(const Bake& b,Id j) {
    const int w=static_cast<int>(b.scalp.width);
    const int x=static_cast<int>(j)%w, y=static_cast<int>(j)/w;
    const auto sample=[&](int u,int v) {
        if (u<0 || v<0 || u>=w || v>=w) return 0.F;
        return b.coverage[static_cast<std::size_t>(v)*w+u]/255.F;
    };
    float amount=sample(x,y);
    if (amount>=.69F) return 1.F;
    const auto across=[&](int u,int v) {
        amount=std::max(amount,std::min(sample(x-u,y-v),sample(x+u,y+v)));
    };
    // A polar atlas spans about 500 mm at the crown. Include opposing
    // roots at both the narrow and wide end of the parting.
    for (const int n : {std::max(1,w/132),std::max(1,w/62)}) {
        const int m=std::max(1,n*7/10);
        across(n,0); across(0,n); across(m,m); across(m,-m);
    }
    return smooth(.11F,.69F,amount);
}

// A short projected stroke plus a soft follicle footprint for each solved
// facial guide. A screen-independent grid bounds the searches per skin texel.
struct Stroke {
    V from,delta,n,pigment,across;
    float inv_length,width,amount,phase;
};
constexpr std::size_t grid=64;
std::size_t cell(float v) {
    return static_cast<std::size_t>(glm::clamp(std::floor(v/5.F)+.5F*grid,0.F,float(grid-1)));
}
using Cells=std::vector<std::vector<Id>>;
std::vector<Stroke> stubble(const Design& d,const Simulation& s,Cells& bins) {
    std::vector<Stroke> hairs;
    for (const auto& g:s.guides) {
        const auto& l=d.layers[g.layer];
        if (l.zone==Zone::scalp || g.points.size()<2 || g.width<.001F) continue;
        const bool lash=l.zone==Zone::upper || l.zone==Zone::lower;
        const bool brow=l.zone==Zone::brows;
        const auto p=g.root.point,n=g.root.normal;
        const auto v=along(g.points,.60F)-p;
        const auto t=v-n*glm::dot(n,v);
        const float reach=lash?.68F:brow?5.8F:7.5F;
        const auto delta=t*std::min(1.F,reach/std::max(glm::length(t),.01F));
        const bool short_hair=l.length<3;
        const float width=std::clamp(g.width*(brow?5.1F:lash?1.8F:short_hair?10.F:2.4F),
                                     .23F,brow?2.3F:lash?.86F:short_hair?8.F:5.35F);
        const float radius=width*1.65F;
        const V a=glm::min(p,p+delta)-radius,b=glm::max(p,p+delta)+radius;
        for (auto y=cell(a.y);y<=cell(b.y);++y) for (auto x=cell(a.x);x<=cell(b.x);++x)
            bins[y*grid+x].push_back(Id(hairs.size()));
        const float opacity=lash?.46F:brow?.54F:short_hair?.04F:.077F;
        hairs.push_back({p,delta,n,l.color*(.74F+.46F*g.variation),unit(glm::cross(t,n),{1,0,0}),
            1/std::max(.04F,glm::dot(delta,delta)),width,opacity*g.weight,2*pi*g.variation});
    }
    return hairs;
}
V shade_strokes(V p,V rgb,const Cells& bins,const std::vector<Stroke>& strokes,float grain) {
    float amount=0;
    V tint{};
    for (const auto idx:bins[cell(p.y)*grid+cell(p.x)]) {
        const auto& h=strokes[idx];
        const auto delta=p-h.from;
        const float depth=glm::dot(delta,h.n);
        if (std::abs(depth)>2.8F) continue;
        const float t=glm::clamp(glm::dot(delta,h.delta)*h.inv_length,0.F,1.F);
        const auto radial=delta-h.n*depth-h.delta*t;
        const float distance=glm::length(radial)/h.width;
        const float penumbra=smooth(1.62F,.04F,distance);
        const float shaft=smooth(.45F,.08F,distance);
        const float streak=std::sin(glm::dot(delta,h.across)*6.25F+h.phase+t*t*1.58F+grain*.41F);
        const float opacity=h.amount*((.48F+.31F*streak)*penumbra+.66F*shaft)*
            (1-.38F*t)*smooth(2.8F,.3F,std::abs(depth));
        amount+=opacity;
        tint+=h.pigment*opacity;
    }
    if (amount<.001F) return rgb;
    return glm::mix(rgb,tint/amount,1.F-std::exp(-amount*(.68F+.83F*grain)));
}
} // namespace

void roots(const Design& d,const Simulation& s,const CharacterMeshBuildResult& mesh,Bake& b,
           std::span<U8> rgba,Id w,Id h,bool portrait,std::span<U8> orm) {
    if (!w || !h || w>16384 || h>16384 || std::size_t(w)*h*4!=rgba.size() ||
        (!orm.empty() && orm.size()!=rgba.size()) || (!b.coverage.empty() &&
        (b.scalp.width>2048U || std::size_t{b.scalp.width}*b.scalp.width!=b.coverage.size())))
        throw std::runtime_error("Invalid hair undercoat image.");
    auto skin=std::ranges::find(mesh.submeshes,"gnm_skin",&CharacterSubmeshBuild::name);
    if (skin==mesh.submeshes.end()) skin=std::ranges::find(mesh.submeshes,"skin",&CharacterSubmeshBuild::name);
    if (skin==mesh.submeshes.end()) throw std::runtime_error("Missing groom skin.");
    const auto each=[&](auto&& fn) {
        skin_texels(mesh,*skin,glm::vec2(float(w),float(h)),s.origin.y-s.mm*150,s.origin.y+s.mm*140,
            [&](V world,int x,int y) {
                const auto p=(world-s.origin)/s.mm;
                if (p.y<-146 || p.y>138 || std::abs(p.x)>140 || p.z<-240) return;
                fn(p,Id(y)*w+Id(x));
            });
    };
    Cells bins(grid*grid);
    const auto strokes=stubble(d,s,bins);
    const bool clean_brows=portrait && d.controls(Zone::brows);
    const bool sheltered=raised_roots(d,b) && !orm.empty();
    // Recover neighbouring forehead pigment in face space across UV seams.
    std::array<V,144> brow_pigment{};
    std::array<float,144> samples{};
    const auto column=[](float x) { return std::clamp(int(72+x),0,143); };
    const auto arch=[](float x) {const float a=(std::abs(x)-31.F)/24;return 19.F-6*a*a;};
    if (clean_brows) each([&](V p,Id i) {
        if (p.z<-3 || std::abs(p.y-arch(p.x)-8.F)>2.F) return;
        auto k=column(p.x);
        brow_pigment[k]+=color(rgba,std::size_t(i)*4); ++samples[k];
    });
    std::vector<bool> painted(std::size_t(w)*h);
    V scalp_tone{};
    Id samples_at_rim=0;
    V cheek_tone{};
    Id cheek_samples=0;
    each([&](V p,Id i) {
        if (painted[i]) return;
        painted[i]=true;
        const auto base=std::size_t(i)*4;
        auto rgb=color(rgba,base);
        const float grain=noise(i+d.seed);
        if (clean_brows && p.z>-3 && std::abs(p.x)<56) {
            const auto k=column(p.x);
            const float strength=smooth(6.4F,2.F,std::abs(arch(p.x)-p.y))*smooth(6,11,std::abs(p.x))*
                smooth(56,49,std::abs(p.x))*smooth(-3,7,p.z);
            if (samples[k]>0) rgb=glm::mix(rgb,brow_pigment[k]/samples[k]*(.93F+.075F*grain),strength);
        }
        if (!b.coverage.empty()) {
            const auto dir=unit((p-s.center)/s.radii);
            const float polar=std::acos(glm::clamp(dir.y,-1.F,1.F));
            const auto uv=glm::vec2(.5F)+glm::vec2(dir.x,dir.z)*
                (.188F*polar/std::max(.0001F,glm::length(glm::vec2(dir.x,dir.z))));
            if (glm::all(glm::greaterThanEqual(uv,glm::vec2(0))) && glm::all(glm::lessThan(uv,glm::vec2(1)))) {
                // The square scalp is first. Other charts share the lower
                // portion of the texture but never enter the scalp mask.
                const Id j=Id(uv.y*b.scalp.width)*b.scalp.width+Id(uv.x*b.scalp.width);
                const auto mask=smooth(.055F,.90F,b.coverage[j]/255.F);
                if (mask>.16F && mask<.65F) { scalp_tone+=rgb; ++samples_at_rim; }
                const auto tint=color(b.scalp.base_color_rgba,std::size_t(j)*4);
                const float strength=glm::clamp(mask*(.86F+.39F*grain),0.F,1.F);
                rgb=glm::mix(rgb,tint*(.82F+.36F*grain),strength);
                if (sheltered) {
                    const auto amount=shelter(b,j);
                    const float roughness=orm[base+1];
                    const float matte=std::max(roughness,250.F+5.F*grain);
                    orm[base+1]=U8(std::round(glm::mix(roughness,matte,amount)));
                    orm[base]=U8(std::round(orm[base]*(1-.24F*amount)));
                }
            }
        }
        if (!b.beard_mask.empty() && p.z>-62.F && p.y<16 && p.y>-151) {
            const auto uv=beard_uv(p);
            if (uv.x>0 && uv.y>0 && uv.x<1 && uv.y<1) {
                const auto w=b.scalp.width;
                const auto beard_height=w/2;
                const auto j=Id(uv.y*float(beard_height))*w+Id(uv.x*w);
                const auto k=b.coverage.size()+j;
                const auto mask=b.beard_mask.at(j)/255.F;
                if (p.y<-24 && p.y>-76 && std::abs(p.x)>36) {
                    cheek_tone+=rgb; ++cheek_samples;
                }
                const auto tint=color(b.scalp.base_color_rgba,k*4);
                rgb=glm::mix(rgb,tint,mask*(.63F+.31F*grain));
            }
        }
        if (!strokes.empty()) rgb=shade_strokes(p,rgb,bins,strokes,grain);
        for (int c=0;c<3;++c) rgba[base+c]=U8(std::round(glm::clamp(rgb[c],0.F,1.F)*255));
    });
    if (cheek_samples) {
        // Subpixel coverage is continuous inside the cutout. Match its
        // unresolved component to this character's unpainted cheek.
        const V tone=cheek_tone/float(cheek_samples);
        auto& pixels=b.scalp.base_color_rgba;
        for (std::size_t i=0;i<b.beard_mask.size();++i) {
            const auto k=4*(b.coverage.size()+i);
            const auto mask=b.beard_mask[i]/255.F;
            const auto tint=glm::mix(tone,color(pixels,k),.17F+.82F*mask);
            for (int j=0;j<3;++j) pixels[k+j]=U8(std::round(glm::clamp(tint[j],0.F,1.F)*255));
        }
    }
    if (samples_at_rim) {
        // An edge texel is a filtered mixture of pigment and the character's
        // own scalp. Avoid a hard black line where a subpixel fiber survives.
        const V skin_tone=scalp_tone/float(samples_at_rim);
        auto& pixels=b.scalp.base_color_rgba;
        for (std::size_t i=0;i<b.coverage.size();++i) {
            const auto factor=.65F*smooth(.93F,.34F,b.coverage[i]/255.F);
            const auto tint=glm::mix(color(pixels,4*i),skin_tone,factor);
            for (int j=0;j<3;++j) pixels[4*i+j]=U8(std::round(glm::clamp(tint[j],0.F,1.F)*255));
        }
    }
}

void shade_portrait(const Design& d,const Simulation& s,const CharacterMeshBuildResult& mesh,Bake& b,
                    const std::filesystem::path& folder,bool preserve_roughness) {
    auto loaded=load_cooked_texture_asset(folder,"portrait_skin.nanetexture.json");
    if (!loaded) throw std::runtime_error(loaded.error().message);
    auto& image=loaded.value();
    if (image.pixel_format!=CookedTexturePixelFormat::rgba8_unorm ||
        image.source_relative_path!="portrait_skin.png" || image.row_stride_bytes!=4ULL*image.width)
        throw std::runtime_error("Groom needs a local RGBA8 portrait skin.");
    // Older portraits can lack an ORM map or use an independent resolution.
    // Only edit a local map that shares the portrait's texel grid.
    CookedTextureAsset response;
    const auto descriptor="portrait_skin_metallic_roughness.nanetexture.json";
    const auto file="portrait_skin_metallic_roughness.png";
    if (raised_roots(d,b) && std::filesystem::is_regular_file(folder/descriptor)) {
        auto map=load_cooked_texture_asset(folder,descriptor);
        if (!map) throw std::runtime_error(map.error().message);
        if (map->source_relative_path==file && map->pixel_format==CookedTexturePixelFormat::rgba8_unorm &&
            map->width==image.width && map->height==image.height && map->row_stride_bytes==image.row_stride_bytes &&
            map->pixels.size()==image.pixels.size()) response=std::move(*map);
    }
    roots(d,s,mesh,b,image.pixels,image.width,image.height,true,response.pixels);
    const auto write=[&](const CookedTextureAsset& texture) {
        const auto png=encode_png_rgba(texture.pixels,texture.width,texture.height);
        if (!png) throw std::runtime_error(png.error);
        std::ofstream out(folder/texture.source_relative_path,std::ios::binary);
        out.write(reinterpret_cast<const char*>(png.bytes.data()),std::streamsize(png.bytes.size()));
        out.close();
        if (!out) throw std::runtime_error("Failed to write the groom undercoat.");
    };
    write(image);
    if (!response.pixels.empty()) {
        if (preserve_roughness) std::filesystem::copy_file(folder/file,folder/"groom_source_roughness.png");
        write(response);
    }
}
} // namespace nane::hair
