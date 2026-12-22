#pragma once
#include "hair_simulation.hpp"
#include "character_hair_contact.hpp"
#include <glm/glm.hpp>

namespace nane::hair {
inline constexpr float pi=3.14159265359F;
inline float smooth(float lo,float hi,float x) noexcept {
    const float t=glm::clamp((x-lo)/(hi-lo),0.F,1.F);
    return t*t*(3.F-2.F*t);
}
inline bool contains(const Layer& l,V v) noexcept {
    return glm::all(glm::greaterThanEqual(v,l.lower)) && glm::all(glm::lessThanEqual(v,l.upper));
}
class Solver {
public:
    Solver(const Design&,const CharacterMeshBuildResult&);
    Simulation solve();
private:
    const Design& design;
    Simulation sim;
    float eye_x{}, lip_y{}, chin_y{};
    CharacterGroomInputs surface;
    CharacterHairContact skin;
    CharacterHairContact obstacles;
    Id layer{};
    Id seed{};
    [[nodiscard]] Root project(V from,V direction,float range) const;
    [[nodiscard]] Root radial(V d) const;
    [[nodiscard]] Root front(float x,float y) const;
    [[nodiscard]] Root eyelid(float x,bool lower) const;
    void settle(Guide g);
    void scalp();
    [[nodiscard]] bool clipped(V p) const;
    void framing_locks();
    void swept_locks();
    void facial();
    void bundle(int lane,V target,Root anchor);
    [[nodiscard]] V direction(float angle,float polar) const;
    [[nodiscard]] float boundary(float angle) const;
};
} // namespace nane::hair
