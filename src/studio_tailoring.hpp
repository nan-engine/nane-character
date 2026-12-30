#pragma once
#include "tailoring.hpp"
#include <deque>
#include <string>
#include <imgui.h>

namespace nane {
class RenderGui;
class RenderPreview;
struct StudioTailoring {
    enum class Result {editing, bake, remove, discard};
    using Id=tailoring::Id;
    using Edge=tailoring::Edge;
    using V2=tailoring::V2;
    using V3=tailoring::V3;
    using Pattern=tailoring::Pattern;
    using Outfit=tailoring::Outfit;

    void init(tailoring::Body,Outfit);
    void clip(const AnimationClip&,float time);
    [[nodiscard]] float clip_time() const {return time_;}
    [[nodiscard]] const AnimationClip& selected_clip() const {return clip_;}
    bool include_motion{};
    [[nodiscard]] const std::string& clip_name() const {return clip_.name;}
    void choose(Id slot);
    void start(Pattern,const tailoring::Garment* resume=nullptr);
    void set_footwear(const tailoring::Footwear&);
    [[nodiscard]] const tailoring::GarmentDetails& detail_mesh();
    void wireframe(bool value) {wire_=value;}
    void set_pin(Id vertex,V3 target,bool toggle=true);
    void recut(Pattern,bool preserve=true);
    void test_pose(Id pose,float blend,bool physical,bool heat,Id bone,std::optional<float> spread={});
    void fit_mode();
    void advance();
    void paint(Id point,Id joint,Id mode,float radius,float strength,float weight);
    void reset_weights();
    void learn_weights(float factor);
    void capture_drape(bool refine=false);
    void remove_drape(Id index,bool with_layers=true);
    void corrections(bool enabled) {corrected_=enabled;}
    [[nodiscard]] bool corrected() const {return testing_ && corrected_ && !physical_ && !samples().empty();}
    [[nodiscard]] const tailoring::Drapes& samples() const {return samples_.at(pattern.slot);}
    [[nodiscard]] const tailoring::FitReport& check();
    [[nodiscard]] const auto& learn_report() const noexcept {return learn_report_;}
    void camera(float degrees,float pitch,float zoom);
    void focus(V3 target);
    [[nodiscard]] const tailoring::Simulation& active() const {return testing_?preview_:sim;}
    [[nodiscard]] bool testing() const {return testing_;}
    [[nodiscard]] bool manual() const {return !manual_.empty();}
    [[nodiscard]] Id pose_index() const {return pose_;}
    [[nodiscard]] Id joint() const {return joint_;}
    [[nodiscard]] bool draping() const {return physical_;}
    [[nodiscard]] bool painting() const {return heat_;}
    [[nodiscard]] bool thickness_map() const {return thickness_map_;}
    void thickness_map(bool enabled) {
        thickness_map_=enabled;
        if (enabled) heat_=strain_=false;
    }
    [[nodiscard]] float blend() const {return blend_;}
    [[nodiscard]] float spread() const {return spread_;}
    [[nodiscard]] const tailoring::Skin& weights();
    void prepare_atlas(RenderGui&,RenderPreview&);
    Result draw(float seconds);
    [[nodiscard]] Outfit finish(Result) const;
    tailoring::Simulation sim;
    Outfit outfit;
    tailoring::ExportOptions bake_options{};
    Pattern pattern;
    bool play{},ask_close{},dirty{};
    std::string error;
private:
    friend struct TailoringEditorTest;
    enum class Tool {move,insert,cutout,slit,sew,unpick};
    using Library=std::array<tailoring::Drapes,tailoring::slots.size()>;
    struct Snapshot { Pattern pattern; tailoring::Sheet sheet; tailoring::Skin manual; Library samples; };
    struct Layout {V2 offset,lo,hi;};
    struct Face { tailoring::Triangle t; bool cloth; Id samples{},visible{}; };
    struct Pixel { float z=-1.e10f; Id face=UINT32_MAX; };
    struct Screen {V2 p;float z;ImU32 color;};
    std::vector<Screen> mannequin_,fabric_;
    tailoring::GarmentDetails details_,support_details_;
    bool refresh_details_=true;
    void footwear_controls();
    std::vector<Face> faces_;
    std::vector<Pixel> depth_;
    void draw_fit(ImDrawList&,V2 tl,V2 br,bool atlas,bool texture,Id body_size);
    std::vector<Layout> layout_;
    std::vector<V2> uv_,lining_uv_,support_uv_,occlusion_;
    float texel_=.5f/1024.f;
    ImTextureID atlas_{};
    bool refresh_atlas_=true;
    bool atlas_error_{};
    std::deque<Snapshot> undo_,redo_;
    tailoring::Simulation preview_;
    struct Layer { tailoring::Simulation fit; Pattern cut; Id first{}; };
    std::vector<Layer> layers_;
    Pattern active_pattern_;
    tailoring::WeightBrush painter_;
    tailoring::Skin manual_,auto_;
    std::optional<tailoring::FitReport> report_;
    std::optional<tailoring::LearnReport> learn_report_;
    Library samples_;
    bool corrected_=true;
    float learn_strength_=.65f;
    AnimationClip clip_;
    float time_{};
    bool testing_{},physical_{},heat_{},stroke_{};
    Id pose_{},joint_{},brush_mode_{};
    float blend_=1, spread_{}, weight_=1, strength_=.44f, radius_=.085f;
    int saved_view_{};
    std::optional<Id> sampled_,last_dab_;
    std::array<char,80> search_{};
    void retest(bool focus);
    void save_stroke();
    void pose_controls();
    void report_controls();
    void touch_weights(ImDrawList&,std::optional<Id>,float scale);
    [[nodiscard]] V3 heat_color(Id) const;
    std::optional<Snapshot> change_;
    std::optional<Pattern> next_;
    std::optional<Id> next_slot_;
    std::optional<Edge> selected_,pending_,moving_;
    std::optional<V2> cut_start_;
    std::optional<Id> held_;
    V3 target_{},focus_{};
    V2 pan_{};
    float zoom_=1,scale_=1,angle_=.23f,pitch_=.03f,brush_=.075f,opening_=.008f;
    float clock_{},flare_=1;
    Id piece_{};
    Tool tool_=Tool::move;
    bool strain_{},thickness_map_{},wire_{},reverse_{},pin_mode_{},single_{},cut_active_{},resume_{};
    bool show_grid_=true, snap_=true, all_fabric_{},compact_{},match_material_{};
    int station_{};
    int view_=0;
    std::string hint_;
    void select(Id);
    void edge_action(Edge,V2,bool in_3d);
    void end_cut(V2);
    void surface_tools(ImDrawList&,std::optional<Id>,V2 hit,float scale);
    void remember();
    void commit(bool rebuild,bool preserve=true);
    void history(bool back);
    void abort(const std::string&);
    void inspector();
    void board(ImVec2 size);
    void fitting(ImVec2 size);
};
} // namespace nane
