#pragma once
#include "hair_simulation.hpp"

namespace nane::hair {
struct Bake {
    std::vector<CookedModelVertex> vertices;
    std::vector<CookedSkinVertex> skin;
    std::vector<Id> indices;
    std::vector<Root> face;
    BakedPbrTextureSet maps;
    Id root_first{};
    BakedPbrTextureSet scalp;
    std::vector<std::uint8_t> height;
    std::vector<std::uint8_t> coverage;
    std::vector<std::uint8_t> beard_mask;
    float relief_m{};
    bool strand_lighting{};
    Id fibers{};
    Id moving_first{}, moving_count{}, moving_points{};
    std::vector<TressFxStrands::Binding> bindings;
    std::vector<TressFxStrands::Attached> attached;
    std::vector<TressFxStrands::Contact> colliders;
    float moving_stiffness{}, moving_gravity{};
    float fiber_radius{};
    Id children_per_guide{},runtime_fibers{},attached_fibers{};
};
struct WeaveChart {
    Id first{}, layer{}, group{}, seed{};
    int stride{};
    std::vector<V> centers;
    std::vector<float> radii;
};
void weave_maps(Bake&,const Design&,const Simulation&,std::span<const WeaveChart>,Id limit);
void runtime_hair(nlohmann::json& model,const Design&,const Bake&,Id base);
void author_lods(CookedModelAsset&,bool fixed_topology);
[[nodiscard]] bool groom_section(std::string_view name) noexcept;
[[nodiscard]] Bake bake(const Design&,const Simulation&,const CharacterMeshBuildResult&,Id texture_limit=2048);
void insert(CharacterMeshBuildResult&,const Bake&,std::vector<std::uint8_t>& morphs);
void resize_morphs(std::vector<std::uint8_t>& bytes,Id prefix,std::span<const Root> bindings);
[[nodiscard]] std::string write_material(const std::filesystem::path&,const BakedPbrTextureSet&);
[[nodiscard]] std::string write_scalp(const std::filesystem::path&,const Bake&);
void bake_scalp(Bake&,const Design&,const Simulation&,const CharacterMeshBuildResult&,Id limit);
void bake_beard(Bake&,const Design&,const Simulation&,const CharacterMeshBuildResult&,Id limit);
[[nodiscard]] glm::vec2 beard_uv(V point);
[[nodiscard]] CookedSkinVertex bind_root(const Root&,const CharacterMeshBuildResult&);
void roots(const Design&,const Simulation&,const CharacterMeshBuildResult&,Bake&,
           std::span<std::uint8_t> rgba,Id width,Id height,bool portrait,std::span<std::uint8_t> orm);
void shade_portrait(const Design&,const Simulation&,const CharacterMeshBuildResult&,Bake&,
                    const std::filesystem::path& folder,bool preserve_roughness=false);
[[nodiscard]] CharacterMeshBuildResult read_body(const std::filesystem::path&,std::vector<std::uint8_t>& morphs);
[[nodiscard]] std::optional<Design> body_design(const std::filesystem::path&);
BakeStats stats(const Bake&,const Design&,const Simulation&);
BakeStats stage_body(const std::filesystem::path& model,const std::filesystem::path& folder,const std::optional<Design>&);
void compact_body(const std::filesystem::path& model,nlohmann::json& doc);
} // namespace nane::hair
