#pragma once
#include "hair_design.hpp"
#include "character_package.hpp"
#include <span>

namespace nane::hair {
struct Root {
    std::array<Id,3> vertices{};
    V weights{};
    V point{}, normal{0,1,0};
};
struct Guide {
    enum class Type { lock, tail, weave, tie, knot };
    Type type{};
    Id layer{}, id{};
    Root root;
    float width{}, variation{}, taper{}, weight = 1;
    float lean{};
    bool cards = true;
    int lane{};
    Id attached_points{};
    std::vector<V> points;
};
struct BaseVertex {
    Root root;
    float coverage{};
    Id layer{};
    glm::vec2 uv{};
    float depth{};
};
struct Simulation {
    V origin{}, center{}, radii{};
    float mm = .001F;
    std::vector<Guide> guides;
    std::vector<BaseVertex> base;
    std::vector<Id> base_indices;
    std::vector<TressFxStrands::Contact> colliders;
    Id contacts{}, particles{};
    float max_change{}, max_stretch{};
    [[nodiscard]] V model(V p) const { return origin + mm*p; }
};
[[nodiscard]] Simulation simulate(const Design&,const CharacterMeshBuildResult&);
[[nodiscard]] Id hash(Id x) noexcept;
[[nodiscard]] float noise(Id x) noexcept;
[[nodiscard]] V unit(V x,V fallback={0,1,0}) noexcept;
[[nodiscard]] V along(std::span<const V> points,float t) noexcept;
} // namespace nane::hair
