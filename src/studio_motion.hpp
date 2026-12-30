#pragma once
#include "skeletal_animation.hpp"
#include "soma_animation.hpp"
#include "character_trash.hpp"
#include "dev_character_store.hpp"
#include <nlohmann/json.hpp>
#include <array>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace nane {
class CharacterStudioShell;
struct StudioSoma;
class ICharacterStudioTool;
struct CharacterToolFrameActions;
struct CharacterFaceParams;
enum class StudioPanel { character, face, animations, wardrobe };
void draw_head_sliders(CharacterFaceParams&, CharacterToolFrameActions&);

struct StudioMotion {
    using Json = nlohmann::json;
    using Path = std::filesystem::path;
    struct Take {
        std::string label;
        Json job;
        std::string store_key{};
    };
    struct Process;
    StudioMotion();
    ~StudioMotion();
    StudioMotion(const StudioMotion&) = delete;
    StudioMotion& operator=(const StudioMotion&) = delete;
    void scan(CharacterStudioShell&);
    DevCharacters dev;
    void attach(CharacterStudioShell&);
    void library(CharacterStudioShell&, ICharacterStudioTool&);
    std::vector<CharacterTrashEntry> trash;
    CharacterTrashEntry pending_delete;
    CharacterTrashEntry active_entry(const CharacterStudioShell&) const;
    void change_trash(CharacterStudioShell&, ICharacterStudioTool&, CharacterTrashEntry, bool restore);
    void animations(CharacterStudioShell&);
    void capture_panel(CharacterStudioShell&, bool soma_rig);
    bool capturing() const noexcept;
    void check_capture_models();
    std::string capture_device(const std::string& backend_name) const;
    int capture_backend{}, capture_dml{-1}, capture_cuda{-1};
    std::string capture_dxgi_label, capture_cuda_label;
    std::array<char, 121> capture_name{"capture"};
    float capture_start{}, capture_duration{};
    bool capture_rotation{}, capture_edit{true};
    Path capture_video;
    Json capture_ready=Json::object(), capture_report=Json::object();
    void properties(CharacterStudioShell&);
    void face_panel(CharacterStudioShell&);
    struct Body {
        int seed{42}, face_seed{42};
        float height{1.72f}, variation{.68f}, face_variation{.65f};
        float torso{}, neck{}, shoulders{}, upper_arm{}, forearm{}, pelvis{}, thigh{}, shin{};
        float chest{}, waist{}, hips{}, arms{}, thighs{}, calves{}, hands{}, feet{}, head{};
        std::array<float,100> body_pca{}, face_pca{};
        std::array<float,3> skin{.76f,.55f,.44f}, hair{.17f,.10f,.07f}, eyes{.24f,.38f,.42f};
        std::array<float,3> base_top{65.f/255,80.f/255,96.f/255}, base_bottom{base_top};
        NLOHMANN_DEFINE_TYPE_INTRUSIVE(Body, seed, face_seed, height, variation, face_variation,
            torso, neck, shoulders, upper_arm, forearm, pelvis, thigh, shin, chest, waist, hips,
            arms, thighs, calves, hands, feet, head, body_pca, face_pca, skin, hair, eyes, base_top, base_bottom)
    };
    bool has_body{}, body_ready{}, has_portrait{}, binary_project{};
    int body_page{1}, face_page{1};
    Body body{}, body_edit{};
    void body_panel(CharacterStudioShell&, bool properties);
    bool build_body(CharacterStudioShell&, const Json& params, std::string slug={}, std::string name={});
    void check_face_models();
    void install_head(CharacterStudioShell&, const Path& source, bool editing);
    bool publish_head(CharacterStudioShell&, std::string& error);
    void bind_imported_head(CharacterStudioShell&, const Path& model);
    void preview_import(CharacterStudioShell&, const Path& model, bool reshape=false);
    void restore_import(CharacterStudioShell&);
    bool save_import(CharacterStudioShell&, std::string& error);
    bool pending_import(const CharacterStudioShell&) const;
    bool saves_game_model(const CharacterStudioShell&) const;
    Path game_model(const CharacterStudioShell&) const;
    Path graft_base;
    bool imported_head_dirty{};
    static bool studio_head(const Path&);
    void sync_identity(const Path&);
    void identity_panel(CharacterStudioShell&);
    bool edit_identity(CharacterStudioShell&, const Json& options);
    bool face_supported(const CharacterStudioShell&) const;
    void include_face_take(CharacterStudioShell&, const Path&, bool include);
    bool start(CharacterStudioShell&, Json request);
    void poll(CharacterStudioShell&, ICharacterStudioTool&);
    bool generating() const noexcept;
    bool building_head() const noexcept;
    void draw_generation(CharacterStudioShell&);
    void stop() noexcept;
    void select(CharacterStudioShell&, const Take&);
    void layer_face(CharacterStudioShell&, const std::string& label);
    void save_copy(CharacterStudioShell&);
    AnimationClip body_preview(const CookedSkeletonAsset&,bool stationary);
    AnimationClip match_source(const CharacterStudioShell&,const std::string&,soma::Extension&) const;
    soma::Document open_layers(const CharacterStudioShell&) const;
    std::string save_layers(CharacterStudioShell&,const StudioSoma&);
    int new_frames{61},new_rate{30};
    bool has_clip(const CharacterStudioShell&, const std::string& name) const;
    void set_removed(CharacterStudioShell&, std::string name, bool remove);
    void sync_selection(CharacterStudioShell&);
    bool fit_target(CharacterStudioShell&,const Json& options);
    void transfer_panel(CharacterStudioShell&,ICharacterStudioTool&);
    void refresh_publication(const CharacterStudioShell&);
    Json publication=Json::object(),transfer_report=Json::object();
    Path transfer_source,transfer_reference;
    struct MeshChoice {std::string source,target; bool selected{};};
    std::vector<MeshChoice> transfer_sections;
    std::vector<std::string> target_sections;
    Json fold_poses=Json::array();
    bool fit_by_bones{},keep_target_weights{true},source_materials{};
    void blender_panel(CharacterStudioShell&, ICharacterStudioTool&);
    void refresh_blend(CharacterStudioShell&);
    void undo_blend(CharacterStudioShell&, ICharacterStudioTool&);
    void activate(CharacterStudioShell&, ICharacterStudioTool&, const Path& target, Json profile);
    Path active_model(const Path& document) const;
    Json source = Json::object(), sources = Json::object();
    Path profile_path;
    bool refreshing{};
    Json summary(const CharacterStudioShell&) const;
    void update_preview(CharacterStudioShell&);
    void detect();
    void check_model();
    const char* generation_hint() const noexcept;
    void remember();
    Json generation(std::string action) const;

    std::unique_ptr<Process> process;
    std::vector<Take> shared, takes;
    std::set<std::string, std::less<>> removed;
    std::vector<Path> exchanges, reference_scenes;
    Path preferred, directory, last_export, blend;
    Path last_soma;
    std::string project, notice, device, model_key, model_error, last_error;
    std::vector<std::string> rigs;
    Json config = Json::object(), info = Json::object();
    std::array<char, 128> filter{}, clip_filter{}, title{"new_take"};
    std::array<char, 2048> prompt{}, model_path{};
    std::array<char, 96> display_name{};
    int backend{}, model{}, version{}, frames{120}, steps{100}, seed{42}, gpu{-1};
    StudioPanel page{StudioPanel::character};
    std::array<char, 121> face_title{"face_take"};
    float face_gain{1.f}, neutral_seconds{};
    bool gnm_ready{}, glr_ready{}, gmr_ready{}, photo_color{true};
    struct Identity {
        int seed{42};
        float blend{};
        std::array<float, 253> adjustments{};
    };
    Identity applied_identity{}, identity_edit{};
    Path identity_head;
    bool editable_identity{true};
    int identity_group{}, identity_page{};
    bool enabled{true}, ready{}, native{}, supported{}, in_place{true}, loop{true};
    float speed{1.f}, first{}, last{};
    std::string current;
    AnimationClip original;
    soma::Extension soma_data;
    soma::Extension trimmed_soma(const AnimationClip&) const;
};
} // namespace nane
