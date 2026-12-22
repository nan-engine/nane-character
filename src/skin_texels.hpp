#pragma once

#include "cooked_model_asset.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <span>

namespace nane {
template<class Mesh, class Part, class Fn>
void skin_texels(const Mesh& source, const Part& part, glm::vec2 size, float low, float high, Fn&& fn) {
    const auto position=[](const CookedModelVertex& v) {
        return glm::vec3(v.position[0],v.position[1],v.position[2]);
    };
    const auto texel = [&](const CookedModelVertex& v) {
        return glm::vec2(v.texcoord[0], 1.F - v.texcoord[1]) * size - .5F;
    };
    const auto cross = [](glm::vec2 a, glm::vec2 b) { return a.x*b.y - a.y*b.x; };
    const auto triangles = std::span(source.indices).subspan(part.first_index, part.index_count);
    for (std::size_t i = 0; i < triangles.size(); i += 3) {
        const auto& a = source.vertices[triangles[i]];
        const auto& b = source.vertices[triangles[i+1]];
        const auto& c = source.vertices[triangles[i+2]];
        const auto pa = position(a), pb = position(b), pc = position(c);
        if (std::min({pa.y,pb.y,pc.y}) >= high || std::max({pa.y,pb.y,pc.y}) <= low) continue;
        const auto ua = texel(a), ub = texel(b), uc = texel(c);
        const auto lo = glm::clamp(glm::min(ua,glm::min(ub,uc)),glm::vec2(0.F),size-1.F);
        const auto hi = glm::clamp(glm::max(ua,glm::max(ub,uc)),glm::vec2(0.F),size-1.F);
        const float area = cross(ub-ua,uc-ua);
        if (!std::isfinite(area) || std::abs(area) < 1.e-7F) continue;
        for (int y = int(std::ceil(lo.y)); y <= int(hi.y); ++y) {
            for (int x = int(std::ceil(lo.x)); x <= int(hi.x); ++x) {
                const auto d = glm::vec2(x,y)-ua;
                const float v = cross(d,uc-ua)/area, w = cross(ub-ua,d)/area;
                if (!std::isfinite(v) || !std::isfinite(w) || v < -.00001F || w < -.00001F || v+w > 1.00001F) continue;
                const auto p = pa + v*(pb-pa) + w*(pc-pa);
                fn(p, x, y);
            }
        }
    }
}
} // namespace nane
