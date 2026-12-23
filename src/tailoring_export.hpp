#pragma once
#include "tailoring.hpp"

namespace nane::tailoring {
// An export job owns the driver palette for the duration of the cook. Shapes
// and animation tracks are ordinary NMR1/Nane channels in the published model.
class DrapeBake {
public:
    void prepare(CharacterMeshBuildResult&,std::vector<std::uint8_t>& morphs,const Outfit&);
    void drive(AnimationClip&) const;
    [[nodiscard]] std::vector<AnimationClip> tests() const;
    [[nodiscard]] bool empty() const noexcept {return groups_.empty();}
private:
    struct Group { Drapes samples; Id first; };
    std::vector<Group> groups_;
    CookedSkeletonAsset rig_;
};
} // namespace nane::tailoring
