#include "hair_bake.hpp"

#include <glm/geometric.hpp>
#include <meshoptimizer.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace nane::hair {
namespace {
// A regular strip or tube emitted by Builder::connect. Infer the grid
// directly from LOD0, including when publishing a saved GNM revision.
// This avoids a second sidecar and never reorders a morph or TressFX ID.
struct Strip {
    Id first{},stride{},rows{};
    float width{},length{},sample{};
};

std::vector<Strip> decode(const CookedModelAsset& model,const CookedModelSubmesh& part) {
    auto range=std::span(model.indices).subspan(part.first_index,part.index_count);
    const auto point=[&](Id index){
        const auto& p=model.vertices.at(index).position;
        return V(p[0],p[1],p[2]);
    };
    std::vector<Strip> strips;
    while (!range.empty()) {
        if (range.size()<6 || range[2]<=range[0]) throw std::runtime_error("Invalid baked groom grid.");
        Strip strip{range[0],range[2]-range[0],1U};
        if (strip.stride<2 || strip.stride>64) throw std::runtime_error("Invalid groom width.");
        const auto row_size=6U*(strip.stride-1);
        Id first=strip.first;
        while (range.size()>=row_size && range[0]==first && range[2]==first+strip.stride) {
            if (std::uint64_t(first)+2ULL*strip.stride>model.vertices.size())
                throw std::runtime_error("Invalid groom strip range.");
            for (Id j=0;j<strip.stride-1;++j) {
                const auto a=first+j,c=a+strip.stride;
                const std::array indices{a,a+1,c,c,a+1,c+1};
                if (!std::ranges::equal(range.subspan(6ULL*j,6),indices))
                    throw std::runtime_error("Unexpected groom topology.");
            }
            if (strip.stride==2) {
                const auto a=point(first),b=point(first+1),c=point(first+2),d=point(first+3);
                strip.width=std::max(strip.width,glm::distance(a,b));
                strip.length+=glm::distance(a+b,c+d)*.5F;
            }
            range=range.subspan(row_size);
            ++strip.rows;
            first+=strip.stride;
        }
        if (strip.rows<2) throw std::runtime_error("Incomplete groom grid.");
        strip.sample=noise(Id(strips.size())+8753U);
        strips.push_back(strip);
    }
    return strips;
}

// Error bands are in model metres at the authored human scale. Preserve
// both ends of every surviving strip and the duplicate UV seam of a tube.
// Thresholds are nested, so a discarded lock never pops back at distance.
constexpr std::array errors{0.F,.00088F,.00185F,.0038F,.0075F,.016F};
static_assert(errors.size()==model_lod_count);

// Keep the two portrait levels identical. The shell is only a few mm off
// the skin, so use a stricter absolute tolerance than for freestanding
// locks. Retain every border vertex and keep the original morph/skin indices.
void root_lods(CookedModelAsset& model,CookedModelSubmesh& part) {
    const auto count=std::size_t(part.index_count);
    const auto first=std::size_t(part.first_index);
    const auto src=std::span(model.indices).subspan(first,count);
    if (count%3 || std::ranges::any_of(src,[&](Id i){return i>=model.vertices.size();}))
        throw std::runtime_error("Invalid groom surface indices.");
    if (count<192) return;
    // Position-equivalent vertices on a face may still have distinct
    // morphs. Lock the chart borders by ID in addition to geometric edges.
    std::vector<std::pair<Id,Id>> edges;
    edges.reserve(count);
    for (std::size_t i=0;i<count;i+=3) for (int j=0;j<3;++j) {
        const auto a=src[i+j],b=src[i+(j+1)%3];
        edges.emplace_back(std::min(a,b),std::max(a,b));
    }
    std::ranges::sort(edges);
    std::vector<unsigned char> locked(model.vertices.size());
    for (std::size_t i=0;i<edges.size();) {
        auto end=i+1;
        while (end<edges.size() && edges[end]==edges[i]) ++end;
        if (end-i!=2) locked[edges[i].first]=locked[edges[i].second]=1;
        i=end;
    }
    constexpr std::array fractions{1.F,1.F,.68F,.40F,.23F,.12F};
    constexpr std::array tolerance{0.F,0.F,.00027F,.00048F,.00080F,.00125F};
    constexpr std::array weights{.0035F,.0035F,.0035F,.044F,.044F};
    constexpr auto flags=meshopt_SimplifyLockBorder | meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute;
    std::vector<Id> reduced(count);
    for (std::size_t level=2;level<model_lod_count;++level) {
        const auto triangles=count/3;
        const auto target=std::size_t(float(triangles)*fractions[level])*3;
        const auto n=meshopt_simplifyWithAttributes(reduced.data(),model.indices.data()+first,count,
            model.vertices.front().position.data(),model.vertices.size(),sizeof(CookedModelVertex),
            model.vertices.front().normal.data(),sizeof(CookedModelVertex),weights.data(),weights.size(),
            locked.data(),target,tolerance[level],flags,nullptr);
        // Allocate another range only for a material reduction. Aliasing
        // the previous LOD avoids bloating small or densely creased charts.
        if (!n || n>=part.lod_count[level-1]*.95F) {
            part.lod_first[level]=part.lod_first[level-1];
            part.lod_count[level]=part.lod_count[level-1];
            continue;
        }
        if (model.indices.size()+n>64000000U) throw std::runtime_error("Groom LOD index budget exceeded.");
        part.lod_first[level]=Id(model.indices.size());
        part.lod_count[level]=Id(n);
        model.indices.insert(model.indices.end(),reduced.begin(),reduced.begin()+n);
    }
}

void append(std::vector<Id>& output,const Strip& s,std::size_t level) {
    const auto rows=s.rows-1;
    const auto columns=s.stride-1;
    Id steps=rows,sides=columns;
    if (columns>1) {
        constexpr std::array cuts{1.F,.79F,.61F,.47F,.36F,.29F};
        constexpr std::array rings{1.F,.80F,.61F,.45F,.35F,.28F};
        sides=std::clamp(Id(std::round(columns*cuts[level])),std::min(columns,4U),columns);
        steps=std::clamp(Id(std::round(rows*rings[level])),std::min(rows,2U),rows);
    } else {
        constexpr std::array thin{1.F,.58F,.26F,.088F,.021F,0.F};
        constexpr std::array locks{1.F,.93F,.72F,.51F,.32F,.18F};
        constexpr std::array long_locks{1.F,1.F,.92F,.76F,.56F,.38F};
        constexpr std::array samples{0U,9U,6U,4U,3U,2U};
        const float keep=s.width<.0017F?thin[level]:s.length>.095F?long_locks[level]:locks[level];
        if (s.sample>=keep) return;
        steps=std::min(rows,samples[level]);
        if (s.length<.025F) steps=std::min(steps,level>2?1U:2U);
    }
    const auto pick=[&](Id i,Id j) {
        return s.first+((i*rows+steps/2)/steps)*s.stride+(j*columns+sides/2)/sides;
    };
    for (Id r=0;r<steps;++r) for (Id col=0;col<sides;++col) {
        const auto a=pick(r,col), b=pick(r,col+1), c=pick(r+1,col), d=pick(r+1,col+1);
        output.insert(output.end(),{a,b,c,c,b,d});
    }
}
} // namespace

bool groom_section(std::string_view name) noexcept {
    return name=="groom" || name=="groom_roots";
}

void author_lods(CookedModelAsset& model,bool fixed_topology) {
    for (auto& p:model.submeshes) {
        if (!fixed_topology && !groom_section(p.name)) continue;
        if (p.first_index>model.indices.size() || p.index_count>model.indices.size()-p.first_index ||
            model.indices.size()>64000000U) throw std::runtime_error("Invalid groom LOD range.");
        p.lod_cull_error.reset();
        p.lod_first.fill(Id(p.first_index));
        p.lod_count.fill(Id(p.index_count));
        p.lod_error=errors;
        if (p.name=="groom_roots") root_lods(model,p);
        if (p.name!="groom") continue;
        const auto strips=decode(model,p);
        for (std::size_t level=1;level<model_lod_count;++level) {
            const auto first=model.indices.size();
            if (p.index_count>64000000U-first) throw std::runtime_error("Groom LOD index budget exceeded.");
            for (const auto& strip:strips) append(model.indices,strip,level);
            p.lod_first[level]=Id(first);
            p.lod_count[level]=Id(model.indices.size()-first);
            if (p.lod_count[level]==p.lod_count[level-1]) {
                model.indices.resize(first);
                p.lod_first[level]=p.lod_first[level-1];
            }
        }
    }
}
} // namespace nane::hair
